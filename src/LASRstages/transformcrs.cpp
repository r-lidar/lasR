#include "transformcrs.h"

#include <algorithm>
#include <limits>
#include <mutex>

// OGRCoordinateTransformation is not thread-safe. Each thread gets a copy of the ones built on the
// main thread rather than new ones that may use another operation (e.g. a grid shift).
LASRtransformcrs::LASRtransformcrs(const LASRtransformcrs& other) : Stage(other)
{
  static std::mutex mutex;
  std::lock_guard<std::mutex> lock(mutex);

  for (const auto& s : other.sources) sources.push_back({s.crs, Transformation(s.transform ? s.transform->Clone() : nullptr)});
  files = other.files;
  current = other.current;
  target_crs = other.target_crs;
  transform_z = other.transform_z;
  xoffset = other.xoffset;
  yoffset = other.yoffset;
  margin = other.margin;
  std::copy(other.extent, other.extent + 4, extent);
}

bool LASRtransformcrs::set_parameters(const nlohmann::json& stage)
{
  int epsg = stage.value("epsg", 0);
  std::string wkt = stage.value("wkt", "");

  try
  {
    if (epsg > 0) target_crs = CRS(epsg, true);
    else if (wkt.size() > 0) target_crs = CRS(wkt, true);
  }
  catch(const std::exception& e)
  {
    last_error = e.what();
    return false;
  }

  // Z is transformed if the target CRS describes the heights (3D or compound CRS)
  int axes = target_crs.get_crs().GetAxesCount();
  if (axes != 2 && axes != 3)
  {
    last_error = "the target CRS must be a 2D or 3D CRS";
    return false;
  }

  transform_z = axes == 3;
  margin = target_crs.get_crs().IsGeographic() ? 1e-7 : 0.01;
  return true;
}

// The same CRS can be written with several WKT
static bool same_crs(const CRS& a, const CRS& b)
{
  if (a == b) return true;
  if (!a.is_valid() || !b.is_valid()) return false;
  OGRSpatialReference sa = a.get_crs();
  OGRSpatialReference sb = b.get_crs();
  return sa.IsSame(&sb);
}

// Z is not transformed: the vertical CRS of the source, if any, still describes it
static CRS keep_vertical(const CRS& target, const CRS& source)
{
  OGRSpatialReference src = source.get_crs();
  const OGR_SRSNode* node = src.GetAttrNode("COMPD_CS|VERT_CS");
  if (node == nullptr) return target;

  char* wkt = nullptr;
  node->exportToWkt(&wkt);
  OGRSpatialReference vertical;
  OGRErr err = vertical.importFromWkt(wkt);
  CPLFree(wkt);
  if (err != OGRERR_NONE) return target;

  OGRSpatialReference horizontal = target.get_crs();
  OGRSpatialReference compound;
  std::string name = std::string(horizontal.GetName()) + " + " + vertical.GetName();
  compound.SetCompoundCS(name.c_str(), &horizontal, &vertical);

  const char* options[] = {"FORMAT=WKT2", nullptr};
  if (compound.exportToWkt(&wkt, options) != OGRERR_NONE) return target;
  CRS crs((std::string(wkt)));
  CPLFree(wkt);
  return crs;
}

void LASRtransformcrs::add_source(const CRS& crs)
{
  sources.push_back({crs, nullptr});
  if (!crs.is_valid() || (transform_z && crs.get_crs().GetAxesCount() != 3)) return;

  // x is the longitude or the easting
  OGRSpatialReference source = crs.get_crs();
  OGRSpatialReference target = target_crs.get_crs();
  source.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

  // A ballpark transformation (e.g. without the geoid grid) does not transform Z
  OGRCoordinateTransformationOptions options;
#if GDAL_VERSION_NUM >= GDAL_COMPUTE_VERSION(3,3,0)
  options.SetBallparkAllowed(!transform_z);
#else
  if (transform_z) return;
#endif
  sources.back().transform.reset(OGRCreateCoordinateTransformation(&source, &target, options));
}

// Receives the source CRS. The next stages receive the target CRS. The transformations are built
// here, on the main thread.
void LASRtransformcrs::set_crs(const CRS& crs)
{
  this->crs = transform_z ? target_crs : keep_vertical(target_crs, crs);
  if (!sources.empty() && crs == sources[0].crs) return;

  sources.clear();
  files.clear();
  add_source(crs);

  // Files in different CRS are each reprojected from their own CRS, unless set_crs() assigned one.
  // A file without CRS gets the CRS received.
  if (file_collection == nullptr || !(crs == file_collection->get_crs())) return;

  const std::vector<Header>& headers = file_collection->get_headers();
  for (size_t i = 0 ; i < headers.size() ; i++)
  {
    int k = 0;
    while (headers[i].crs.is_valid() && k < (int)sources.size() && !same_crs(sources[k].crs, headers[i].crs)) k++;
    if (k == (int)sources.size()) add_source(headers[i].crs);
    files[file_collection->get_files()[i].string()] = k;
  }
}

// Bounding box of the reprojected box. The edges are sampled because they are curved.
static bool reproject_bbox(OGRCoordinateTransformation* transform, double& xmin, double& ymin, double& xmax, double& ymax, int n = 20)
{
  if (transform == nullptr) return false;

  std::vector<double> x, y;
  for (int i = 0 ; i <= n ; i++)
  {
    double px = xmin + (xmax - xmin) * i / n;
    double py = ymin + (ymax - ymin) * i / n;
    x.insert(x.end(), {px, px, xmin, xmax});
    y.insert(y.end(), {ymin, ymax, py, py});
  }

  std::vector<int> ok(x.size());
  CPLPushErrorHandler(CPLQuietErrorHandler);
  transform->Transform((int)x.size(), x.data(), y.data(), nullptr, ok.data());
  CPLPopErrorHandler();
  if (std::count(ok.begin(), ok.end(), 0) > 0) return false;

  xmin = *std::min_element(x.begin(), x.end());
  ymin = *std::min_element(y.begin(), y.end());
  xmax = *std::max_element(x.begin(), x.end());
  ymax = *std::max_element(y.begin(), y.end());
  return true;
}

// Like transform_with() with a matrix: the next stages receive the reprojected extent. The extent
// of files in different CRS mixes their coordinates: it is the union of the reprojected files.
void LASRtransformcrs::get_extent(double& xmin, double& ymin, double& xmax, double& ymax)
{
  double x0 = xmin, y0 = ymin, x1 = xmax, y1 = ymax;

  if (sources.size() == 1)
  {
    if (!reproject_bbox(sources[0].transform.get(), x0, y0, x1, y1, 1000)) return;
  }
  else
  {
    x0 = y0 = std::numeric_limits<double>::max();
    x1 = y1 = std::numeric_limits<double>::lowest();

    const std::vector<Header>& headers = file_collection->get_headers();
    for (size_t i = 0 ; i < headers.size() ; i++)
    {
      double a = headers[i].min_x, b = headers[i].min_y, c = headers[i].max_x, d = headers[i].max_y;
      if (!reproject_bbox(sources[files[file_collection->get_files()[i].string()]].transform.get(), a, b, c, d)) return;
      x0 = std::min(x0, a);
      y0 = std::min(y0, b);
      x1 = std::max(x1, c);
      y1 = std::max(y1, d);
    }
  }

  // Same margin as the chunks, see set_chunk()
  xmin = extent[0] = x0 - margin;
  ymin = extent[1] = y0 - margin;
  xmax = extent[2] = x1 + margin;
  ymax = extent[3] = y1 + margin;

  // Same offset for every chunk
  xoffset = std::round((xmin + xmax) / 2);
  yoffset = std::round((ymin + ymax) / 2);
}

// Like transform_with() with a matrix: the next stages receive the reprojected chunk
bool LASRtransformcrs::set_chunk(Chunk& chunk)
{
  // Files in different CRS: the CRS of the files of the chunk
  if (sources.size() > 1)
  {
    current = files[chunk.main_files[0]];

    std::vector<std::string> all = chunk.main_files;
    all.insert(all.end(), chunk.neighbour_files.begin(), chunk.neighbour_files.end());
    for (const auto& file : all)
    {
      if (files[file] != current)
      {
        last_error = "files in different CRS cannot be read together (buffer or query)";
        return false;
      }
    }

    if (!transform_z && !same_crs(keep_vertical(target_crs, sources[current].crs), crs))
    {
      last_error = "the files do not have the same vertical CRS";
      return false;
    }
  }

  const Source& s = sources[current];

  if (s.transform == nullptr)
  {
    if (!s.crs.is_valid())
      last_error = "cannot reproject the point cloud. Does it have a CRS?";
    else if (transform_z && s.crs.get_crs().GetAxesCount() != 3)
      last_error = "the target CRS describes the heights but the CRS of the point cloud does not. Assign one with set_crs()";
    else
      last_error = "no transformation from the CRS of the point cloud to the target CRS";
    return false;
  }

  double diagonal = std::hypot(chunk.xmax - chunk.xmin, chunk.ymax - chunk.ymin);

  if (!reproject_bbox(s.transform.get(), chunk.xmin, chunk.ymin, chunk.xmax, chunk.ymax))
  {
    warning("cannot reproject the extent of the chunk %s\n", chunk.name.c_str());
    return Stage::set_chunk(chunk);
  }

  // Buffer in the units of the target CRS
  if (diagonal > 0) chunk.buffer *= std::hypot(chunk.xmax - chunk.xmin, chunk.ymax - chunk.ymin) / diagonal;

  // The points are rounded to the scale factor and may fall slightly outside the chunk. The chunk
  // stays inside the extent given to the next stages.
  chunk.xmin = std::max(chunk.xmin - margin, extent[0]);
  chunk.ymin = std::max(chunk.ymin - margin, extent[1]);
  chunk.xmax = std::min(chunk.xmax + margin, extent[2]);
  chunk.ymax = std::min(chunk.ymax + margin, extent[3]);

  // A reprojected circle is not a circle
  if (chunk.shape == ShapeType::CIRCLE) chunk.shape = ShapeType::RECTANGLE;

  return Stage::set_chunk(chunk);
}

bool LASRtransformcrs::process(PointCloud*& las)
{
  const Source& s = sources[current];

  // The transformation was chosen from the CRS of the file
  if (!same_crs(las->header->crs, s.crs))
  {
    last_error = "the point cloud has no CRS or not the CRS of its file";
    return false;
  }

  Attribute& attrx = las->header->schema.attributes[AttributeCore::X];
  Attribute& attry = las->header->schema.attributes[AttributeCore::Y];

  // X and Y are stored as scaled integers. The scale factors change if the coordinates were floating
  // points (PCD) or between degrees and a linear unit. 1e-7 degree is about 1 cm.
  double xscale = attrx.scale_factor;
  double yscale = attry.scale_factor;
  bool geographic = target_crs.get_crs().IsGeographic();
  if (attrx.type != AttributeType::INT32 || attry.type != AttributeType::INT32 || s.crs.get_crs().IsGeographic() != geographic)
    xscale = yscale = geographic ? 1e-7 : 0.01;

  // By batch: one by one is much slower
  const size_t batch = 65536;
  std::vector<double> x(batch), y(batch), z(batch);
  std::vector<unsigned char*> data(batch);
  std::vector<int> ok(batch);
  const double max = std::numeric_limits<int>::max();
  size_t total = 0;
  size_t dropped = 0;
  bool more = true;

  Point p;
  p.set_schema(&las->header->schema);
  AttributeAccessor set_z("Z");

  while (more)
  {
    size_t n = 0;
    while (n < batch && (more = las->read_point()))
    {
      x[n] = las->point.get_x();
      y[n] = las->point.get_y();
      z[n] = las->point.get_z();
      data[n] = las->point.data;
      n++;
    }

    CPLPushErrorHandler(CPLQuietErrorHandler);
    if (n > 0) s.transform->Transform((int)n, x.data(), y.data(), transform_z ? z.data() : nullptr, ok.data());
    CPLPopErrorHandler();
    total += n;

    for (size_t i = 0 ; i < n ; i++)
    {
      // If the extent could not be reprojected
      if (ok[i] && std::isnan(xoffset))
      {
        xoffset = std::round(x[i]);
        yoffset = std::round(y[i]);
      }

      double X = std::round((x[i] - xoffset) / xscale);
      double Y = std::round((y[i] - yoffset) / yscale);

      // Outside the domain of the transformation or not storable on 32 bits
      p.data = data[i];
      if (!ok[i] || !(std::fabs(X) <= max) || !(std::fabs(Y) <= max))
      {
        p.set_deleted();
        dropped++;
        continue;
      }

      p.set_X(X);
      p.set_Y(Y);
      if (transform_z) set_z(&p, z[i]);
    }
  }

  // A missing geoid grid fails every point
  if (transform_z && total > 0 && dropped == total)
  {
    last_error = "no transformation of the heights. PROJ may need a geoid grid, see https://cdn.proj.org";
    return false;
  }

  // A float or a double becomes an integer in the same bytes
  attrx.type = attry.type = AttributeType::INT32;
  attrx.scale_factor = xscale;
  attry.scale_factor = yscale;
  attrx.value_offset = xoffset;
  attry.value_offset = yoffset;
  las->header->crs = crs;
  las->clean_spatialindex(); // the points moved

  if (dropped > 0)
  {
    warning("%lu points that cannot be reprojected were discarded\n", (unsigned long)dropped);
    las->delete_deleted();
  }

  las->update_header();

  return true;
}
