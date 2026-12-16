#include "sampling.h"
#include "Grid.h"
#include "openmp.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

/*
 * Comment on computing strategies. There are two computing strategies:
 *
 * 1. using unordered_map or unordered_set do DO NOT alloc memory for each pixel/voxel (especially
 *    voxels) because most of them are not populated. This is memory efficient for large datasets and
 *    tiny resolutions where the number of voxels would be huge.
 * 2. using a bitset of a std::vector. ALL pixels/voxels are allocated. This is much faster (because of the
 *    cost of the hash map mainly) but may require to alloc a lot of memory.
 */

// POISSON SAMPLING
bool LASRsamplingpoisson::set_parameters(const nlohmann::json& stage)
{
  distance = stage.at("distance");
  if (distance <= 0) { last_error = "distance must be > 0"; return false; }
  shuffle_size = stage.value("shuffle_size", 10000);
  return true;
}

bool LASRsamplingpoisson::process(PointCloud*& las)
{
  double r_square = distance*distance;
  double res = distance; // Cell size for the grid

  std::unordered_map<int, std::vector<PointXYZ>> uregistry;
  std::vector<std::vector<PointXYZ>> vregistry;
  bool use_vregistry = false;

  std::vector<int> index(las->npoints);
  std::iota(index.begin(), index.end(), 0);
  shuffle(index, shuffle_size);

  double rxmin = las->header->min_x;
  double rymin = las->header->min_y;
  double rzmin = las->header->min_z;
  double rxmax = las->header->max_x;
  double rymax = las->header->max_y;
  double rzmax = las->header->max_z;

  rxmin = ROUNDANY(rxmin - 0.5 * res, res);
  rymin = ROUNDANY(rymin - 0.5 * res, res);
  rzmin = ROUNDANY(rzmin - 0.5 * res, res);
  rxmax = ROUNDANY(rxmax + 0.5 * res, res);
  rymax = ROUNDANY(rymax + 0.5 * res, res);
  rzmax = ROUNDANY(rzmax + 0.5 * res, res);

  size_t length = (rxmax - rxmin) / res + 1; // +1: truncation and rounding of negative coordinates may leave the grid one cell short (#354)
  size_t width  = (rymax - rymin) / res + 1;
  size_t height = (rzmax - rzmin) / res + 1;
  size_t nvoxels = length*width*height;

  if (nvoxels < INT_MAX/sizeof(std::vector<PointXYZ>)) // Cells numbers are stored has int
  {
    vregistry.resize(nvoxels);
    use_vregistry = true;
  }

  progress->reset();
  progress->set_prefix("Poisson disk sampling");
  progress->set_total(index.size());

  int n = 0;

  // Loop in a random order
  for (int i : index)
  {
    las->seek(i);
    if (las->point.get_deleted()) continue;
    if (pointfilter.filter(&las->point))
    {
      //las->delete_point();
      continue;
    }

    double px = las->point.get_x();
    double py = las->point.get_y();
    double pz = las->point.get_z();

    // Voxel of this point
    int nx = std::floor((px - rxmin) / res);
    int ny = std::floor((py - rymin) / res);
    int nz = std::floor((pz - rzmin) / res);
    nx = std::clamp(nx, 0, (int)length-1); // Floating point errors may put a point on the edge
    ny = std::clamp(ny, 0, (int)width-1);  // one cell outside the grid (#354)
    nz = std::clamp(nz, 0, (int)height-1);

    int vkey = nx + ny*length + nz*length*width;
    // Do we retain this point? We will look into the 27 neighbors to find if it is not too close to an already inserted points
    bool valid = true;

    // Check the central voxel, this should be enough in most cases and allows to skip the 26 neighbors
    // >>>>>
    if (use_vregistry)
    {
      for (const auto& p : vregistry[vkey])
      {
        double dist_square = (px - p.x) * (px - p.x) +  (py - p.y) * (py - p.y) + (pz - p.z) * (pz - p.z);
        if (dist_square < r_square)
        {
          valid = false;
          break;
        }
      }
    }
    else
    {
      auto it = uregistry.find(vkey);
      if (it != uregistry.end())
      {
        for (const auto& p : it->second)
        {
          double dist_square = (px - p.x) * (px - p.x) +  (py - p.y) * (py - p.y) + (pz - p.z) * (pz - p.z);
          if (dist_square < r_square)
          {
            valid = false;
            break;
          }
        }
      }
    }
    // >>>>>

    if (valid)
    {
      for (int dx = -1; dx <= 1 && valid; ++dx)
      {
        for (int dy = -1; dy <= 1 && valid; ++dy)
        {
          for (int dz = -1; dz <= 1; ++dz)
          {
            if (dx == 0 && dy == 0 && dz == 0) continue;

            int key2 = (nx+dx) + (ny+dy)*length + (nz+dz)*length*width;
            if (use_vregistry && (key2 < 0 || key2 >= (int)vregistry.size())) continue; // This happens at the edges where the voxels are not allocated

            // If there are points the voxel
            if (use_vregistry)
            {
              for (const auto& p : vregistry[key2])
              {
                double dist_square = (px - p.x) * (px - p.x) +  (py - p.y) * (py - p.y) + (pz - p.z) * (pz - p.z);
                if (dist_square < r_square)
                {
                  valid = false;
                  break;
                }
              }
            }
            else
            {
              auto it = uregistry.find(key2);
              if (it != uregistry.end())
              {
                for (const auto& p : it->second)
                {
                  double dist_square = (px - p.x) * (px - p.x) +  (py - p.y) * (py - p.y) + (pz - p.z) * (pz - p.z);
                  if (dist_square < r_square)
                  {
                    valid = false;
                    goto insert;
                  }
                }
              }
            }
          }
        }
      }
    }

    insert:

    if (valid)
    {
      if (use_vregistry)
        vregistry[vkey].emplace_back(px, py, pz);
      else
        uregistry[vkey].emplace_back(px, py, pz);

      n++;
    }
    else
    {
      las->point.set_deleted();
    }

    (*progress)++;
    progress->show();
    if (progress->interrupted()) break;
  }

  progress->done();

  las->update_header();
  las->delete_deleted();

  if (verbose) print(" sampling retained %d points\n", n);

  return true;
}

// VOXEL
bool LASRsamplingvoxels::set_parameters(const nlohmann::json& stage)
{
  res = stage.at("res");
  if (res <= 0) { last_error = "res must be > 0"; return false; }
  shuffle_size = stage.value("shuffle_size", 10000);
  return true;
}

bool LASRsamplingvoxels::process(PointCloud*& las)
{
  std::unordered_set<int64_t> uregistry;
  std::vector<bool> bitregistry;
  bool use_bitregistry = false;

  std::vector<int> index(las->npoints);
  std::iota(index.begin(), index.end(), 0);
  shuffle(index, shuffle_size);

  double rxmin = las->header->min_x;
  double rymin = las->header->min_y;
  double rzmin = las->header->min_z;
  double rxmax = las->header->max_x;
  double rymax = las->header->max_y;
  double rzmax = las->header->max_z;

  rxmin = ROUNDANY(rxmin - 0.5 * res, res);
  rymin = ROUNDANY(rymin - 0.5 * res, res);
  rzmin = ROUNDANY(rzmin - 0.5 * res, res);
  rxmax = ROUNDANY(rxmax + 0.5 * res, res);
  rymax = ROUNDANY(rymax + 0.5 * res, res);
  rzmax = ROUNDANY(rzmax + 0.5 * res, res);

  int length = (rxmax - rxmin)/res + 1; // +1: truncation and rounding of negative coordinates may leave the grid one cell short (#354)
  int width  = (rymax - rymin)/res + 1;
  int height = (rzmax - rzmin)/res + 1;

  size_t nvoxels = (size_t)length*(size_t)width*(size_t)height;
  if (nvoxels < INT_MAX) // Cells numbers are stored has int
  {
    bitregistry.resize(nvoxels);
    use_bitregistry = true;
  }

  progress->reset();
  progress->set_prefix("voxel sampling");
  progress->set_total(index.size());

  int n = 0;

  for (int i : index)
  {
    las->seek(i);
    if (las->point.get_deleted()) continue;
    if (pointfilter.filter(&las->point))
    {
      //las->delete_point();
      continue;
    }

    // Voxel of this point
    int nx = std::floor((las->point.get_x() - rxmin) / res);
    int ny = std::floor((las->point.get_y() - rymin) / res);
    int nz = std::floor((las->point.get_z() - rzmin) / res);
    nx = std::clamp(nx, 0, length-1);
    ny = std::clamp(ny, 0, width-1);
    nz = std::clamp(nz, 0, height-1);
    int64_t key = nx + (int64_t)ny*length + (int64_t)nz*length*width; // 64 bits: length*width*height may exceed INT_MAX

    // Do we retain this point ? We look into the registry to know if the voxel exist. If not, we retain the point.
    if (use_bitregistry)
    {
      if (!bitregistry[key])
      {
        bitregistry[key] = true;
        n++;
      }
      else
      {
        las->delete_point();
      }
    }
    else
    {
      if (uregistry.insert(key).second)
        n++;
      else
        las->delete_point();
    }

    (*progress)++;
    progress->show();
    if (progress->interrupted()) break;
  }

  progress->done();

  las->update_header();
  las->delete_deleted();

  if (verbose) print(" sampling retained %d points\n", n);

  return true;
}

// PIXEL
bool LASRsamplingpixels::set_parameters(const nlohmann::json& stage)
{
  res = stage.at("res");
  if (res <= 0) { last_error = "res must be > 0"; return false; }
  method = stage.value("method", "random");
  use_attribute = stage.value("use_attribute", "Z");
  shuffle_size = stage.value("shuffle_size", 10000);

  if (method != "random" && method != "min" && method != "max")
  {
    last_error = "Invalid method " + method;
    return false;
  }

  return true;
}

bool LASRsamplingpixels::process(PointCloud*& las)
{
  if (method == "random") return random(las);
  if (method == "max") return highest(las);
  if (method == "min") return highest(las, false);
  return true;
}

bool LASRsamplingpixels::random(PointCloud*& las)
{
  std::unordered_set<int> uregistry;
  std::vector<bool> bitregistry;
  bool use_bitregistry = false;

  std::vector<int> index(las->npoints);
  std::iota(index.begin(), index.end(), 0);
  shuffle(index, shuffle_size);

  double rxmin = las->header->min_x;
  double rymin = las->header->min_y;
  double rxmax = las->header->max_x;
  double rymax = las->header->max_y;
  Grid grid(rxmin, rymin, rxmax, rymax, res);

  size_t npixels = grid.get_ncells();
  if (npixels < INT_MAX) // Cells numbers are stored has int
  {
    bitregistry.resize(npixels);
    use_bitregistry = true;
  }

  progress->reset();
  progress->set_prefix("pixel sampling");
  progress->set_total(index.size());

  int n = 0;
  for (int i : index)
  {
    las->seek(i);
    if (las->point.get_deleted()) continue;
    if (pointfilter.filter(&las->point)) continue;

    // Pixel of this point
    double x = std::clamp(las->point.get_x(), grid.get_xmin(), grid.get_xmax()); // Points on the edges can be a few ulps outside the grid (#354)
    double y = std::clamp(las->point.get_y(), grid.get_ymin(), grid.get_ymax());
    int key = grid.cell_from_xy(x, y);

    // Do we retain this point ? We look into the registry to know if the pixel exist. If not, we retain the point.
    if (use_bitregistry)
    {
      if (!bitregistry[key])
      {
        bitregistry[key] = true;
        n++;
      }
      else
      {
        las->delete_point();
      }
    }
    else
    {
      if (uregistry.insert(key).second)
        n++;
      else
        las->delete_point();
    }

    (*progress)++;
    progress->show();
    if (progress->interrupted()) break;
  }

  progress->done();

  las->update_header();
  las->delete_deleted();

  if (verbose) print(" sampling retained %d points\n", n);

  return true;
}

bool LASRsamplingpixels::highest(PointCloud*& las, bool high)
{
  int n = las->npoints;

  std::vector<std::pair<int, double>> registry;

  double rxmin = las->header->min_x;
  double rymin = las->header->min_y;
  double rxmax = las->header->max_x;
  double rymax = las->header->max_y;
  Grid grid(rxmin, rymin, rxmax, rymax, res);

  size_t npixels = grid.get_ncells();
  if (npixels < INT_MAX) // Cells numbers are stored has int
  {
    registry.resize(npixels);

    if (high)
      std::fill(registry.begin(), registry.end(), std::make_pair(0, -std::numeric_limits<double>::infinity()));
    else
      std::fill(registry.begin(), registry.end(), std::make_pair(0, std::numeric_limits<double>::infinity()));
  }
  else
  {
    last_error = "Too many cells";
    return false;
  }

  AttributeAccessor accessor(use_attribute);

  while (las->read_point())
  {
    if (pointfilter.filter(&las->point)) continue;

    double x = las->point.get_x();
    double y = las->point.get_y();
    double z = accessor(&las->point);
    x = std::clamp(x, grid.get_xmin(), grid.get_xmax()); // Points on the edges can be a few ulps outside the grid (#354)
    y = std::clamp(y, grid.get_ymin(), grid.get_ymax());
    int cell = grid.cell_from_xy(x,y);

    if ((high && registry[cell].second < z) || (!high && registry[cell].second > z))
      registry[cell] = {las->current_point, z};
  }

  while (las->read_point())
  {
    if (pointfilter.filter(&las->point)) continue;

    double x = las->point.get_x();
    double y = las->point.get_y();
    x = std::clamp(x, grid.get_xmin(), grid.get_xmax()); // Points on the edges can be a few ulps outside the grid (#354)
    y = std::clamp(y, grid.get_ymin(), grid.get_ymax());
    int cell = grid.cell_from_xy(x,y);

    if (registry[cell].first != las->current_point)
      las->point.set_deleted();
  }

  las->update_header();
  las->delete_deleted();

  if (verbose) print(" sampling retained %d points\n", n);

  return true;
}