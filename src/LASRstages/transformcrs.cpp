#include "transformcrs.h"

#include <algorithm>
#include <limits>
#include <mutex>

// OGRCoordinateTransformation is not thread-safe. Each thread gets a copy of the ones built on the
// main thread rather than new ones that may use another operation (e.g. a grid shift).
LASRtransformcrs::Source::Source(const Source& other) : crs(other.crs)
{
  static std::mutex mutex;
  std::lock_guard<std::mutex> lock(mutex);
  transform.reset(other.transform->Clone());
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
  if ((axes != 2 && axes != 3) || target_crs.get_crs().IsGeocentric())
  {
    last_error = "the target CRS must be a 2D or 3D CRS, not geocentric";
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

  OGRSpatialReference vertical;
  vertical.SetRoot(node->Clone());

  OGRSpatialReference horizontal = target.get_crs();
  OGRSpatialReference compound;
  std::string name = std::string(horizontal.GetName()) + " + " + vertical.GetName();
  compound.SetCompoundCS(name.c_str(), &horizontal, &vertical);

  char* wkt = nullptr;
  const char* options[] = {"FORMAT=WKT2", nullptr};
  if (compound.exportToWkt(&wkt, options) != OGRERR_NONE) return target;
  CRS crs((std::string(wkt)));
  CPLFree(wkt);
  return crs;
}

void LASRtransformcrs::add_source(const CRS& crs)
{
  if (!crs.is_valid())
    throw std::runtime_error("cannot reproject the point cloud. Does it have a CRS?");
  if (transform_z && crs.get_crs().GetAxesCount() != 3)
    throw std::runtime_error("the target CRS describes the heights but the CRS of the point cloud does not. Assign one with set_crs()");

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
  if (transform_z) throw std::runtime_error("the transformation of the heights requires GDAL >= 3.3");
#endif
  Source s(crs);
  s.transform.reset(OGRCreateCoordinateTransformation(&source, &target, options));
  if (s.transform == nullptr) throw std::runtime_error("no transformation from the CRS of the point cloud to the target CRS");
  sources.push_back(std::move(s));
}

// Receives the source CRS. The next stages receive the target CRS. The transformations are built
// here, on the main thread.
void LASRtransformcrs::set_crs(const CRS& crs)
{
  this->crs = transform_z ? target_crs : keep_vertical(target_crs, crs);
  if (file_collection == nullptr) return; // the pipeline is parsed but not executed
  if (!sources.empty() && crs == sources[0].crs) return;

  sources.clear();
  files.clear();
  add_source(crs);

  // Files in different CRS are each reprojected from their own CRS, unless set_crs() assigned one.
  // A file without CRS gets the CRS received.
  if (!(crs == file_collection->get_crs())) return;

  const std::vector<Header>& headers = file_collection->get_headers();
  for (size_t i = 0 ; i < headers.size() ; i++)
  {
    int k = 0;
    while (headers[i].crs.is_valid() && k < (int)sources.size() && !same_crs(sources[k].crs, headers[i].crs)) k++;
    if (k == (int)sources.size()) add_source(headers[i].crs);
    if (!transform_z && !same_crs(keep_vertical(target_crs, sources[k].crs), this->crs)) throw std::runtime_error("the files do not have the same vertical CRS");
    files[file_collection->get_files()[i].string()] = k;
  }
}

// Bounding box of the reprojected box. The edges are sampled because they are curved.
static void reproject_bbox(OGRCoordinateTransformation* transform, double& xmin, double& ymin, double& xmax, double& ymax, int n = 20)
{
  if (xmin >= std::numeric_limits<double>::max()) return; // empty PCD file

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
  if (std::count(ok.begin(), ok.end(), 0) > 0) throw std::runtime_error("cannot reproject the extent of the point cloud");

  xmin = *std::min_element(x.begin(), x.end());
  ymin = *std::min_element(y.begin(), y.end());
  xmax = *std::max_element(x.begin(), x.end());
  ymax = *std::max_element(y.begin(), y.end());
}

// Like transform_with() with a matrix: the next stages receive the reprojected extent. The extent
// of files in different CRS mixes their coordinates: it is the union of the reprojected files.
void LASRtransformcrs::get_extent(double& xmin, double& ymin, double& xmax, double& ymax)
{
  if (sources.empty()) return; // the pipeline is parsed but not executed

  double x0 = xmin, y0 = ymin, x1 = xmax, y1 = ymax;

  if (sources.size() == 1)
  {
    reproject_bbox(sources[0].transform.get(), x0, y0, x1, y1, 1000);
  }
  else
  {
    x0 = y0 = std::numeric_limits<double>::max();
    x1 = y1 = std::numeric_limits<double>::lowest();

    const std::vector<Header>& headers = file_collection->get_headers();
    for (size_t i = 0 ; i < headers.size() ; i++)
    {
      double a = headers[i].min_x, b = headers[i].min_y, c = headers[i].max_x, d = headers[i].max_y;
      reproject_bbox(sources[files[file_collection->get_files()[i].string()]].transform.get(), a, b, c, d);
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
  }

  double diagonal = std::hypot(chunk.xmax - chunk.xmin, chunk.ymax - chunk.ymin);

  reproject_bbox(sources[current].transform.get(), chunk.xmin, chunk.ymin, chunk.xmax, chunk.ymax);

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
  if (attrx.type != AttributeType::INT32 || attry.type != AttributeType::INT32 || s.crs.get_crs().IsGeographic() != target_crs.get_crs().IsGeographic())
    xscale = yscale = margin;

  // By batch: one by one is much slower
  const size_t batch = 65536;
  std::vector<double> x(batch), y(batch), z(batch);
  std::vector<unsigned char*> data(batch);
  std::vector<int> ok(batch);
  const double max = std::numeric_limits<int>::max();
  bool more = true;
  bool failed = false;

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

    for (size_t i = 0 ; i < n ; i++)
    {
      double X = std::round((x[i] - xoffset) / xscale);
      double Y = std::round((y[i] - yoffset) / yscale);

      // Outside the domain of the transformation or not storable on 32 bits
      if (!ok[i] || !(std::fabs(X) <= max) || !(std::fabs(Y) <= max))
      {
        failed = true;
        continue;
      }

      las->point.data = data[i];
      las->point.set_X(X);
      las->point.set_Y(Y);
      if (transform_z) set_z(&las->point, z[i]);
    }
  }

  // A float or a double becomes an integer in the same bytes
  attrx.type = attry.type = AttributeType::INT32;
  attrx.scale_factor = xscale;
  attry.scale_factor = yscale;
  attrx.value_offset = xoffset;
  attry.value_offset = yoffset;
  las->header->crs = crs;
  las->clean_spatialindex(); // the points moved

  las->update_header();

  // After the loop: a lasrcloud must stay readable
  if (failed)
  {
    last_error = "some points cannot be reprojected or are too far to be stored with this scale factor";
    if (transform_z) last_error += ". PROJ may need a geoid grid, see https://cdn.proj.org";
    return false;
  }

  return true;
}
