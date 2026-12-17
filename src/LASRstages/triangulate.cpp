#include <cmath>
#include <random>

#include "triangulate.h"
#include "Raster.h"
#include "Shape.h"
#include "openmp.h"
#include "NA.h"

#include "FastGridPartition2D.h"

#include "delaunator/delaunator.hpp"
#include "nanoflann/nanoflann.h"

LASRtriangulate::LASRtriangulate()
{
  npoints = 0;
  las = nullptr;
  d = nullptr;
  vector.set_geometry_type(wkbMultiPolygon25D);
}

bool LASRtriangulate::set_parameters(const nlohmann::json& stage)
{
  double max_edge = stage.at("max_edge");
  use_attribute = stage.at("use_attribute");

  keep_large = max_edge < 0;
  trim = max_edge*max_edge;

  return true;
}

bool LASRtriangulate::process(PointCloud*& las)
{
  this->las = las;

  progress->reset();
  progress->set_prefix("Delaunay triangulation");
  progress->set_total(0);
  progress->show();

  std::vector<double> coords;

  // Add an angstrom of noise to fix #217
  // Honnextly I don't now why.
  std::default_random_engine gen(std::random_device{}());
  std::normal_distribution<double> noise(0.0, 1e-10);

  // For numerical stability
  double xoffset = (las->header->min_x+las->header->max_x)/2;
  double yoffset = (las->header->min_y+las->header->max_y)/2;

  Point* p;
  while (las->read_point())
  {
    p = &las->point;
    if (pointfilter.filter(p)) continue;
    coords.push_back(p->get_x() - xoffset + noise(gen));
    coords.push_back(p->get_y() - yoffset + noise(gen));
    index_map.push_back(las->current_point);
    npoints++;
  }

  // Other stage that use the triangulation should handle d == nullptr
  if (coords.size() < 6) return true;

  try
  {
    d = new delaunator::Delaunator(coords);
  }
  catch(const std::exception& e)
  {
    last_error = std::string("In delaunator: ") + e.what();
    progress->done();
    return false;
  }

  progress->done();

  return true;
}

bool LASRtriangulate::interpolate(std::vector<double>& res, const Raster* raster)
{
  AttributeAccessor accessor(use_attribute);

  int n = (raster == nullptr) ? las->npoints : raster->get_ncells();
  res.resize(n);
  std::fill(res.begin(), res.end(), NA_F64);

  if (d == nullptr) return true;
  if (res.size() == 0) return true; // Fix #40

  progress->reset();
  progress->set_total(d->triangles.size()/3);
  progress->set_prefix("Interpolation");
  progress->set_ncpu(ncpu);
  progress->show();

  // The next for loop is at the level a nested parallel region. Printing the progress bar
  // is not thread safe. We first check that we are in outer thread 0
  bool main_thread = omp_get_thread_num() == 0;

  FastGridPartition2D index(*las);

  // 1. loop through the triangles, search the points inside triangle, interpolate
  #pragma omp parallel for num_threads(ncpu)
  for (unsigned int i = 0 ; i < d->triangles.size() ; i+=3)
  {
    if (progress->interrupted()) continue;

    int id;
    Point A,B,C;
    A.set_schema(&las->header->schema);
    B.set_schema(&las->header->schema);
    C.set_schema(&las->header->schema);

    id = index_map[d->triangles[i]];
    las->get_point(id, &A);

    id = index_map[d->triangles[i+1]];
    las->get_point(id, &B);

    id = index_map[d->triangles[i+2]];
    las->get_point(id, &C);

    PointXYZ a(A.get_x(), A.get_y(), accessor(&A));
    PointXYZ b(B.get_x(), B.get_y(), accessor(&B));
    PointXYZ c(C.get_x(), C.get_y(), accessor(&C));

    TriangleXYZ triangle(a, b, c);

    // Delaunator may return zero-area triangles along collinear hull edges (#355). They
    // still "contain" points on their edge and interpolate to NaN, overwriting the
    // valid value computed in the adjacent non-degenerate triangle.
    double cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (cross == 0 || !std::isfinite(cross)) continue;

    // Interpolate in this triangle if the longest edge fulfill requirements
    bool keep_triangle = (keep_large) ? triangle.square_max_edge_size() > trim : triangle.square_max_edge_size() < trim;
    if (trim == 0 || keep_triangle)
    {
      if (raster)
      {
        // Generate the raster points in this triangle
        double xres = raster->get_xres();
        double yres = raster->get_yres();
        double minx = ROUNDANY(triangle.xmin(), xres) - 0.5 * xres;
        double miny = ROUNDANY(triangle.ymin(), yres) - 0.5 * yres;
        double maxx = ROUNDANY(triangle.xmax(), xres) + 0.5 * xres;
        double maxy = ROUNDANY(triangle.ymax(), yres) + 0.5 * yres;

        for (double x = minx ; x <= maxx ; x += xres)
        {
          for (double y = miny ; y <= maxy ; y += yres)
          {
            if (!triangle.contains({x,y})) continue;

            PointXYZ p(x,y);
            triangle.linear_interpolation(p);

            if (!std::isfinite(p.z)) continue;
            int cell = raster->cell_from_xy(x,y);
            if (cell != -1) res[cell] = p.z;
          }
        }
      }
      else
      {
        std::vector<PointXYI> points;
        index.lookup<TriangleXYZ>(triangle, points);

        for (auto& pt : points)
        {
          PointXYZ p(pt.x, pt.y);
          triangle.linear_interpolation(p);
          if (std::isfinite(p.z)) res[pt.i] = p.z;
        }
      }
    }

    if (main_thread)
    {
      // can only be called in outer thread 0 AND is internally thread safe being called only in outer thread 0
      #pragma omp critical
      {
        (*progress)++;
        progress->show();
      }
    }
  }

  progress->done();

  // 2. Points not covered by any triangle are extrapolated (#270)
  if (raster == nullptr) nearest_neighbour_extrapolation(res);

  return true;
}

// Points not covered by any triangle are given the value of the nearest vertex of the
// triangulation (1-NN extrapolation, #270). Holes deliberately created by max_edge are
// preserved: when the triangulation is trimmed, only points outside the convex hull are
// extrapolated.
void LASRtriangulate::nearest_neighbour_extrapolation(std::vector<double>& res)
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

  //Point-in-polygon test because we don't want to nn 
  //interpolate points in missing triangle when using max_size
  auto in_polygon = [](double x, double y, const std::vector<double>& px, const std::vector<double>& py)
  {
    bool inside = false;
    size_t n = px.size();
    for (size_t i = 0, j = n - 1 ; i < n ; j = i++)
    {
      if (((py[i] > y) != (py[j] > y)) && (x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i]))
        inside = !inside;
    }
    return inside;
  };

  AttributeAccessor accessor(use_attribute);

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
  std::vector<double> values;
  cloud.xy.reserve(2*index_map.size());
  values.reserve(index_map.size());

  Point P;
  P.set_schema(&las->header->schema);
  for (int id : index_map)
  {
    las->get_point(id, &P);
    cloud.xy.push_back(P.get_x() - xoffset);
    cloud.xy.push_back(P.get_y() - yoffset);
    values.push_back(accessor(&P));
  }

  // Convex hull of the triangulation. Delaunator's hull indexes the same points as index_map
  std::vector<double> hx, hy;
  if (trim != 0)
  {
    size_t e = d->hull_start;
    do
    {
      hx.push_back(cloud.xy[2*e]);
      hy.push_back(cloud.xy[2*e+1]);
      e = d->hull_next[e];
    } while (e != d->hull_start);
  }

  KDTreeXY tree(2, cloud, nanoflann::KDTreeSingleIndexAdaptorParams(10));

  #pragma omp parallel for num_threads(ncpu)
  for (size_t k = 0 ; k < missing.size() ; k++)
  {
    unsigned int i = missing[k];

    Point Q;
    Q.set_schema(&las->header->schema);
    las->get_point(i, &Q);

    double query[2] = { Q.get_x() - xoffset, Q.get_y() - yoffset };

    if (trim != 0 && in_polygon(query[0], query[1], hx, hy)) continue;

    KDTreeXY::IndexType idx;
    KDTreeXY::DistanceType dist;
    if (tree.knnSearch(query, 1, &idx, &dist) == 1)
      res[i] = values[idx];
  }
}

bool LASRtriangulate::contour(std::vector<Edge>& e) const
{
  // d is nullptr if the triangulation was not computed because we do not have enough points.
  // In this case 'contour' should not fail
  if (d == nullptr) return true; // # nocov

  std::unordered_set<Edge> edges;

  progress->reset();
  progress->set_prefix("Delaunay contours");
  progress->set_total(d->triangles.size()/3);
  progress->set_ncpu(ncpu);
  progress->show();

  // The next for loop is at the level a nested parallel region. Printing the progress bar
  // is not thread safe. We first check that we are in outer thread 0
  bool main_thread = omp_get_thread_num() == 0;

  #pragma omp parallel for num_threads(ncpu)
  for (unsigned int i = 0 ; i < d->triangles.size() ; i+=3)
  {
    if (progress->interrupted()) continue;

    int id;
    Point a, b, c;
    a.set_schema(&las->header->schema);
    b.set_schema(&las->header->schema);
    c.set_schema(&las->header->schema);

    id = index_map[d->triangles[i]];
    las->get_point(id, &a);

    id = index_map[d->triangles[i+1]];
    las->get_point(id, &b);

    id = index_map[d->triangles[i+2]];
    las->get_point(id, &c);

    TriangleXYZ triangle(a, b, c);

    bool keep_triangle = (keep_large) ? triangle.square_max_edge_size() > trim : triangle.square_max_edge_size() < trim;
    if (trim == 0 || keep_triangle)
    {
      triangle.make_clock_wise();

      Edge AB = {triangle.A, triangle.B};
      Edge BC = {triangle.B, triangle.C};
      Edge CA = {triangle.C, triangle.A};

      #pragma omp critical
      {
        if (edges.count(AB) > 0) edges.erase(AB); else edges.insert(AB);
        if (edges.count(BC) > 0) edges.erase(BC); else edges.insert(BC);
        if (edges.count(CA) > 0) edges.erase(CA); else edges.insert(CA);
      }
    }

    if (main_thread)
    {
      #pragma omp critical
      {
        // can only be called in outer thread 0 AND is internally thread safe being called only in outer thread 0
        (*progress)++;
        progress->show();
      }
    }
  }

  for (const auto& elmt : edges) e.push_back(elmt);

  return true;
}

bool LASRtriangulate::write()
{
  if (ofile.empty()) return true;

  AttributeAccessor accessor(use_attribute);

  progress->set_total(d->triangles.size()/3);
  progress->set_prefix("Write triangulation");
  progress->show();

  auto start_time = std::chrono::high_resolution_clock::now();

  std::vector<TriangleXYZ> triangles;

  for (unsigned int i = 0 ; i < d->triangles.size(); i+=3)
  {
    int id;
    Point A,B,C;
    A.set_schema(&las->header->schema);
    B.set_schema(&las->header->schema);
    C.set_schema(&las->header->schema);

    id = index_map[d->triangles[i]];
    las->get_point(id, &A);

    id = index_map[d->triangles[i+1]];
    las->get_point(id, &B);

    id = index_map[d->triangles[i+2]];
    las->get_point(id, &C);

    TriangleXYZ triangle(A, B, C);

    bool keep_triangle = (keep_large) ? triangle.square_max_edge_size() > trim : triangle.square_max_edge_size() < trim;
    if (trim == 0 || keep_triangle)
    {
      triangle.make_clock_wise();
      triangles.push_back(triangle);
    }

    (*progress)++;
    progress->show();
    if (progress->interrupted()) break;
  }

  progress->done();

  #pragma omp critical (write_triangulation)
  {
    vector.write(triangles);
  }

  if (verbose)
  {
    // # nocov start
    auto end_time = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time);
    float second = (float)duration.count()/1000.0f;
    print("  Writing Delaunay triangulation took %.2f sec\n", second);
    // # nocov end
  }

  return true;
}

void LASRtriangulate::clear(bool last)
{
  coords.clear();
  index_map.clear();
  delete d;
  d = nullptr;
  npoints = 0;
}
