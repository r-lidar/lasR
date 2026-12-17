#include <cmath>
#include "transformwith.h"
#include "triangulate.h"
#include "NA.h"
#include "nanoflann/nanoflann.h"

bool LASRtransformwith::set_parameters(const nlohmann::json& stage)
{
  std::string op = stage.value("operator", "-");
  attribute = stage.value("store_in_attribute", "");
  bilinear = stage.value("bilinear", true);

  if (op == "-")
    this->op = SUB;
  else if (op == "+")
    this->op = ADD;
  else if (op == "=")
    this->op = SET;
  else
  {
    last_error = "invalid operator '" + op + "'. Supported operators are '-', '+' and '='";
    return false;
  }

  if (this->op == SET && attribute.empty())
  {
    last_error = "operator '=' requires 'store_in_attribute' to be set";
    return false;
  }

  return true;
}

// LASRtransformwith with an Affine Transformation Matrix is special: it modified the extend of the point cloud
// and thus affects subsequent stages bounding boxes. This method updates the bounding box
// in the parser to assign the proper bbox to the next stages
void LASRtransformwith::get_extent(double& xmin, double& ymin, double& xmax, double& ymax)
{
  auto it = connections.begin();
  StageMatrix* mat = dynamic_cast<StageMatrix*>(it->second);
  if (mat != nullptr)
  {
    double z0 = 0;
    double x1 = xmin;
    double y1 = ymin;
    double x2 = xmax;
    double y2 = ymin;
    double x3 = xmax;
    double y3 = ymax;
    double x4 = xmin;
    double y4 = ymax;

    mat->transform(x1, y1, z0);
    mat->transform(x2, y2, z0);
    mat->transform(x3, y3, z0);
    mat->transform(x4, y4, z0);

    this->xmin = std::min(std::min(x1, x2), std::min(x3, x4));
    this->ymin = std::min(std::min(y1, y2), std::min(y3, y4));
    this->xmax = std::max(std::max(x1, x2), std::max(x3, x4));
    this->ymax = std::max(std::max(y1, y2), std::max(y3, y4));
  }

  xmin = this->xmin;
  ymin = this->ymin;
  xmax = this->xmax;
  ymax = this->ymax;
}

// LASRtransformwith with an Affine Transformation Matrix is special: it modified the extend of the point cloud
// and thus affects subsequent stages bounding boxes. This method updates the chunk bounding box
// in the parser to assign the proper bbox to the next stages
bool LASRtransformwith::set_chunk(Chunk& chunk)
{
  Stage::set_chunk(chunk);

  auto it = connections.begin();
  StageMatrix* mat = dynamic_cast<StageMatrix*>(it->second);
  if (mat != nullptr)
  {
    double x1 = xmin;
    double y1 = ymin;
    double z1 = 0;
    double x2 = xmax;
    double y2 = ymin;
    double z2 = 0;
    double x3 = xmax;
    double y3 = ymax;
    double z3 = 0;
    double x4 = xmin;
    double y4 = ymax;
    double z4 = 0;

    mat->transform(x1, y1, z1);
    mat->transform(x2, y2, z2);
    mat->transform(x3, y3, z3);
    mat->transform(x4, y4, z4);

    this->xmin = std::min(std::min(x1, x2), std::min(x3, x4));
    this->ymin = std::min(std::min(y1, y2), std::min(y3, y4));
    this->xmax = std::max(std::max(x1, x2), std::max(x3, x4));
    this->ymax = std::max(std::max(y1, y2), std::max(y3, y4));

    chunk.xmin = this->xmin;
    chunk.ymin = this->ymin;
    chunk.xmax = this->xmax;
    chunk.ymax = this->ymax;
  }

  return true;
}

bool LASRtransformwith::process(PointCloud*& las)
{
  if (connections.empty())
  {
    last_error = "unitialized pointer to Stage"; // # nocov
    return false; // # nocov
  }

  auto it = connections.begin();
  LASRtriangulate* triangulation = dynamic_cast<LASRtriangulate*>(it->second);
  StageRaster* rasterization = dynamic_cast<StageRaster*>(it->second);
  StageMatrix* mat = dynamic_cast<StageMatrix*>(it->second);

  // The stage is neither a triangulation nor a raster stage
  if (triangulation == nullptr && rasterization == nullptr && mat == nullptr)
  {
    last_error = "invalid dynamic cast. Expecting a pointer to LASRtriangulate, LASalgorithmRaster or LASRicp"; // # nocov
    return false; // # nocov
  }

  // With a triangulation or a raster we are only updating Z
  if (triangulation != nullptr || rasterization != nullptr)
  {
    AttributeAccessor set_and_get_value("Z");

    if (!attribute.empty())
    {
      int index = las->header->schema.get_attribute_index(attribute);

      if (index == -1)
      {
        last_error = "invalid attribute";
        return false;
      }

      Attribute* attr = &las->header->schema.attributes[index];
      AttributeType data_type = attr->type;

      if (data_type != AttributeType::INT32 && data_type != AttributeType::DOUBLE)
      {
        last_error = "the attribute " + attribute + " must be of type 'int' or 'double'";
        return false;
      }

      if (data_type == AttributeType::INT32 && attr->scale_factor == 1)
      {
        attr->scale_factor = las->header->schema.attributes[AttributeCore::Z].scale_factor;
        //last_error = "the attribute " + attribute + " is of type 'int' but does not have as scale factor";
        //return false;
      }

      set_and_get_value = AttributeAccessor(attribute);
    }

    std::vector<double> hag;

    if (triangulation != nullptr)
    {
      if (!triangulation->interpolate(hag, nullptr))
        return false;
    }
    else if (rasterization != nullptr)
    {
      const Raster& raster = rasterization->get_raster();
      hag.resize(las->npoints);
      std::fill(hag.begin(), hag.end(), NA_F64);

      while (las->read_point())
      {
        float val;
        if (bilinear)
          val = raster.get_value_bilinear(las->point.get_x(), las->point.get_y());
        else
          val = raster.get_value(las->point.get_x(), las->point.get_y());

        if (val != raster.get_nodata()) hag[las->current_point] = val;
      }

      // Points on nodata are extrapolated (#270)
      nearest_neighbour_extrapolation(raster, las, hag);
    }

    unsigned int deleted = 0;
    while (las->read_point())
    {
      double z = hag[las->current_point];

      if (z == NA_F64 || !std::isfinite(z))
      {
        // SET assigns a label/value into a named attribute; on nodata
        // we leave the existing attribute value untouched rather than
        // dropping the point (which is the right behavior for HAG-style
        // normalization but not for label-style assignment).
        if (op == SET) continue;

        las->delete_point();
        deleted++;
        continue;
      }

      switch(op)
      {
      case SUB: z = las->point.get_z() - z; break;
      case ADD: z = las->point.get_z() + z; break;
      case SET: /* z is already the raster/TIN value, no Z math */ break;
      default: last_error = "internal error, invalid operator"; return false; break; // # nocov
      }

      set_and_get_value(&las->point, z);
    }

    las->update_header();
    las->delete_deleted();

    //if (deleted) warning("%u points outside delaunay triangulation were discarded\n", deleted);
    if (deleted == hag.size()) warning("No Delaunay triangulation. All points were discarded\n");
  }
  // With a matrix we are transforming the 3 coordinates
  else if (mat != nullptr)
  {
    double x = 0;
    double y = 0;
    double z = 0;

    double new_xoffset = las->header->schema.attributes[AttributeCore::X].value_offset;
    double new_yoffset = las->header->schema.attributes[AttributeCore::Y].value_offset;
    double new_zoffset = las->header->schema.attributes[AttributeCore::Z].value_offset;

    mat->transform(new_xoffset, new_yoffset, new_zoffset);

    while (las->read_point())
    {
      x = las->point.get_x();
      y = las->point.get_y();
      z = las->point.get_z();

      mat->transform(x,y,z);

      las->point.set_X((x-new_xoffset)/las->header->schema.attributes[AttributeCore::X].scale_factor);
      las->point.set_Y((y-new_yoffset)/las->header->schema.attributes[AttributeCore::Y].scale_factor);
      las->point.set_Z((z-new_zoffset)/las->header->schema.attributes[AttributeCore::Z].scale_factor);
    }

    las->header->schema.attributes[AttributeCore::X].value_offset = new_xoffset;
    las->header->schema.attributes[AttributeCore::Y].value_offset = new_yoffset;
    las->header->schema.attributes[AttributeCore::Z].value_offset = new_zoffset;

    las->seek(0);

    las->update_header();
  }

  return true;
}

// Points on nodata are given the value of the nearest valid cell (1-NN extrapolation, #270)
void LASRtransformwith::nearest_neighbour_extrapolation(const Raster& raster, PointCloud* las, std::vector<double>& res) const
{
  // Minimal 2D point set for nanoflann (interleaved x,y). kdtree_get_bbox() is variadic because
  // a local class cannot have a member template; returning false means "compute the bbox yourself"
  struct XYCloud
  {
    std::vector<double> xy;
    size_t kdtree_get_point_count() const { return xy.size()/2; }
    double kdtree_get_pt(const size_t idx, int dim) const { return xy[2*idx+dim]; }
    bool kdtree_get_bbox(...) const { return false; }
  };

  using KDTreeXY = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, XYCloud>, XYCloud, 2>;

  std::vector<unsigned int> missing;
  for (unsigned int i = 0 ; i < res.size() ; i++)
  {
    if (res[i] == NA_F64 || !std::isfinite(res[i]))
      missing.push_back(i);
  }

  if (missing.empty()) return;

  // For numerical stability
  double xoffset = (las->header->min_x+las->header->max_x)/2;
  double yoffset = (las->header->min_y+las->header->max_y)/2;

  XYCloud cloud;
  std::vector<float> values;
  for (int cell = 0 ; cell < raster.get_ncells() ; cell++)
  {
    float val = raster.get_value(cell);
    if (val == raster.get_nodata() || !std::isfinite(val)) continue;
    cloud.xy.push_back(raster.x_from_cell(cell) - xoffset);
    cloud.xy.push_back(raster.y_from_cell(cell) - yoffset);
    values.push_back(val);
  }

  if (values.empty()) return;

  KDTreeXY tree(2, cloud, nanoflann::KDTreeSingleIndexAdaptorParams(10));

  Point Q;
  Q.set_schema(&las->header->schema);
  for (unsigned int i : missing)
  {
    las->get_point(i, &Q);
    double query[2] = { Q.get_x() - xoffset, Q.get_y() - yoffset };
    KDTreeXY::IndexType idx;
    KDTreeXY::DistanceType dist;
    if (tree.knnSearch(query, 1, &idx, &dist) == 1)
      res[i] = values[idx];
  }
}

bool LASRtransformwith::connect(const std::list<std::unique_ptr<Stage>>& pipeline, const std::string& uid)
{
  Stage* s = search_connection(pipeline, uid);

  if (s == nullptr) return false;

  LASRtriangulate* p = dynamic_cast<LASRtriangulate*>(s);
  StageRaster* q = dynamic_cast<StageRaster*>(s);
  StageMatrix* m = dynamic_cast<StageMatrix*>(s);

  if (p)
    set_connection(p);
  else if(q)
    set_connection(q);
  else if (m)
    set_connection(m);
  else
  {
    last_error = "Incompatible stage combination for 'transform_with'"; // # nocov
    return false; // # nocov
  }

  return true;
}