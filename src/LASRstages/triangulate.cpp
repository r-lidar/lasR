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

namespace
{
  // nanoflann adaptor over 2D points (x,y interleaved)
  struct XYAdaptor
  {
    const std::vector<double>& xy;
    XYAdaptor(const std::vector<double>& xy) : xy(xy) {}
    inline size_t kdtree_get_point_count() const { return xy.size()/2; }
    inline double kdtree_get_pt(const size_t idx, int dim) const { return xy[2*idx+dim]; }
    template<class BBOX> bool kdtree_get_bbox(BBOX&) const { return false; }
  };

  using KDTree2D = nanoflann::KDTreeSingleIndexAdaptor<nanoflann::L2_Simple_Adaptor<double, XYAdaptor>, XYAdaptor, 2>;
}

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

  return true;
}

// Fallback for the points that interpolate() left NA (not covered by any triangle). Each such point gets
// the inverse distance weighted value (weights 1/d^p, 2D distance) of its k nearest vertices among those
// within rmax. A point with no vertex within rmax remains NA. Works without triangulation (d == nullptr).
bool LASRtriangulate::extrapolate(std::vector<double>& res, int k, double p, double rmax) const
{
  if (index_map.empty()) return true;

  std::vector<size_t> missing;
  for (size_t i = 0 ; i < res.size() ; i++)
  {
    if (res[i] == NA_F64 || !std::isfinite(res[i])) missing.push_back(i);
  }

  if (missing.empty()) return true;

  // For numerical stability
  double xoffset = (las->header->min_x+las->header->max_x)/2;
  double yoffset = (las->header->min_y+las->header->max_y)/2;

  // Coordinates and values of the vertices. Only built when needed and freed on return.
  AttributeAccessor accessor(use_attribute);
  std::vector<double> xy(2*index_map.size());
  std::vector<double> z(index_map.size());

  Point V;
  V.set_schema(&las->header->schema);
  for (size_t j = 0 ; j < index_map.size() ; j++)
  {
    las->get_point(index_map[j], &V);
    xy[2*j] = V.get_x() - xoffset;
    xy[2*j+1] = V.get_y() - yoffset;
    z[j] = accessor(&V);
  }

  XYAdaptor adaptor(xy);
  KDTree2D kdtree(2, adaptor, nanoflann::KDTreeSingleIndexAdaptorParams(10));

  double rmax2 = rmax*rmax;

  // There are no more neighbours than vertices
  size_t kmax = std::min<size_t>(k, index_map.size());

  size_t nfilled = 0;

  #pragma omp parallel num_threads(ncpu)
  {
    Point P;
    P.set_schema(&las->header->schema);

    std::vector<KDTree2D::IndexType> indices(kmax);
    std::vector<double> dists(kmax);

    #pragma omp for reduction(+:nfilled)
    for (size_t m = 0 ; m < missing.size() ; m++)
    {
      if (progress->interrupted()) continue;

      size_t i = missing[m];

      if (!las->get_point(i, &P)) continue;

      double query[2] = { P.get_x() - xoffset, P.get_y() - yoffset };
      size_t n = kdtree.knnSearch(query, kmax, indices.data(), dists.data());

      // dists are squared distances sorted in increasing order
      double sum_w = 0;
      double sum_wz = 0;
      for (size_t j = 0 ; j < n ; j++)
      {
        double d2 = dists[j];
        if (d2 > rmax2) break;

        if (d2 == 0)
        {
          sum_w = 1;
          sum_wz = z[indices[j]];
          break;
        }

        double w = 1/std::pow(d2, p/2);
        sum_w += w;
        sum_wz += w*z[indices[j]];
      }

      if (sum_w > 0)
      {
        res[i] = sum_wz/sum_w;
        nfilled++;
      }
    }
  }

  // Without triangulation all the values are extrapolated. If none could be, the behaviour (and the
  // warning of transform_with()) is the same as without extrapolation.
  if (d == nullptr && nfilled > 0)
  {
    unsigned int n = index_map.size();
    warning("No Delaunay triangulation. Values were extrapolated from the %u triangulated point%s\n", n, (n > 1) ? "s" : "");
  }

  return true;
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
