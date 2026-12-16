#include "sampling.h"
#include "Grid.h"
#include "openmp.h"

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
  shuffle_size = stage.value("shuffle_size", 10000);

  if (distance <= 0)
  {
    last_error = "distance must be > 0";
    return false;
  }

  return true;
}

bool LASRsamplingpoisson::process(PointCloud*& las)
{
  double r_square = distance*distance;
  double res = distance; // Cell size for the grid

  std::unordered_map<size_t, std::vector<PointXYZ>> uregistry;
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

  size_t length = voxel_count(rxmin, rxmax, res, (las->header->max_x - rxmin) / res);
  size_t width  = voxel_count(rymin, rymax, res, (las->header->max_y - rymin) / res);
  size_t height = voxel_count(rzmin, rzmax, res, (las->header->max_z - rzmin) / res);

  // A count that does not fit in an int (0) is clamped to INT_MAX, unlike in sampling_voxel: the far
  // voxels merge into the last one, which only adds distance checks. Clamping is monotone and does not
  // increase the distance between indices, so two points closer than distance are still in the same
  // or adjacent voxels. The keys are size_t: they may wrap around and collide in uregistry, same effect.
  if (length == 0) length = INT_MAX;
  if (width == 0) width = INT_MAX;
  if (height == 0) height = INT_MAX;

  double nvoxels = (double)length*width*height; // double: no wrap-around

  if (nvoxels < INT_MAX/sizeof(std::vector<PointXYZ>)) // Cells numbers are stored has int
  {
    vregistry.resize((size_t)nvoxels);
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

    // Voxel of this point. As in sampling_voxel, the clamped indices give vkey < nvoxels
    int nx = voxel_index(px, rxmin, res, length);
    int ny = voxel_index(py, rymin, res, width);
    int nz = voxel_index(pz, rzmin, res, height);

    size_t vkey = nx + ny*length + nz*length*width;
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

            // This happens at the edges where the voxels are not allocated. Checked on each axis and not
            // with vregistry.size(), which is 0 when uregistry is used
            if (nx+dx < 0 || ny+dy < 0 || nz+dz < 0 || nx+dx >= (int)length || ny+dy >= (int)width || nz+dz >= (int)height) continue;
            size_t key2 = (nx+dx) + (ny+dy)*length + (nz+dz)*length*width;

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
  shuffle_size = stage.value("shuffle_size", 10000);

  if (res <= 0)
  {
    last_error = "res must be > 0";
    return false;
  }

  return true;
}

bool LASRsamplingvoxels::process(PointCloud*& las)
{
  std::unordered_set<Voxel, VoxelHash> uregistry; // Keyed by the three indices: no overflow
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

  int length = voxel_count(rxmin, rxmax, res, (las->header->max_x - rxmin) / res);
  int width  = voxel_count(rymin, rymax, res, (las->header->max_y - rymin) / res);
  int height = voxel_count(rzmin, rzmax, res, (las->header->max_z - rzmin) / res);
  if (length == 0 || width == 0 || height == 0)
  {
    last_error = "res is too small for the extent: more than 2^31 - 1 voxels along an axis";
    return false;
  }

  double nvoxels = (double)length*width*height; // double: no wrap-around
  if (nvoxels < INT_MAX) // Cells numbers are stored has int
  {
    bitregistry.resize((size_t)nvoxels);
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

    // Voxel of this point. The counts are >= 1 and the indices are clamped into [0, count-1], so
    // 0 <= key < length*width*height = nvoxels, the size of bitregistry. bitregistry is used only
    // if nvoxels < INT_MAX, so key does not overflow (#354: unclamped indices wrote past the end).
    int nx = voxel_index(las->point.get_x(), rxmin, res, length);
    int ny = voxel_index(las->point.get_y(), rymin, res, width);
    int nz = voxel_index(las->point.get_z(), rzmin, res, height);

    // Do we retain this point ? We look into the registry to know if the voxel exist. If not, we retain the point.
    if (use_bitregistry)
    {
      int key = nx + ny*length + nz*length*width;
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
      if (uregistry.insert(Voxel(nx, ny, nz)).second)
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
  method = stage.value("method", "random");
  use_attribute = stage.value("use_attribute", "Z");
  shuffle_size = stage.value("shuffle_size", 10000);

  if (res <= 0)
  {
    last_error = "res must be > 0";
    return false;
  }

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
  std::unordered_set<int64_t> uregistry;
  std::vector<bool> bitregistry;
  bool use_bitregistry = false;

  std::vector<int> index(las->npoints);
  std::iota(index.begin(), index.end(), 0);
  shuffle(index, shuffle_size);

  double rxmin = las->header->min_x;
  double rymin = las->header->min_y;
  double rxmax = las->header->max_x;
  double rymax = las->header->max_y;

  // A Grid of more than INT_MAX cells cannot be built (its number of cells is an int): the cells of
  // LargeGrid, the same geometry in 64 bits, go in the hash set instead.
  LargeGrid lgrid(rxmin, rymin, rxmax, rymax, res);
  bool large = lgrid.get_ncells() > INT_MAX;
  if (large && !lgrid.valid())
  {
    last_error = "res is too small for the extent: more than 2^31 - 1 columns or rows";
    return false;
  }
  Grid grid = large ? Grid() : Grid(rxmin, rymin, rxmax, rymax, res);

  size_t npixels = grid.get_ncells();
  if (!large && npixels < INT_MAX) // Cells numbers are stored has int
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
    double x = las->point.get_x();
    double y = las->point.get_y();
    int64_t key = large ? lgrid.cell_from_xy_clamped(x, y) : grid.cell_from_xy_clamped(x, y);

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
  if (grid_ncells(rxmin, rymin, rxmax, rymax, res) > INT_MAX)
  {
    last_error = "res is too small for the extent: more than 2^31 - 1 cells";
    return false;
  }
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
    int cell = grid.cell_from_xy_clamped(x,y);

    if ((high && registry[cell].second < z) || (!high && registry[cell].second > z))
      registry[cell] = {las->current_point, z};
  }

  while (las->read_point())
  {
    if (pointfilter.filter(&las->point)) continue;

    double x = las->point.get_x();
    double y = las->point.get_y();
    int cell = grid.cell_from_xy_clamped(x,y);

    if (registry[cell].first != las->current_point)
      las->point.set_deleted();
  }

  las->update_header();
  las->delete_deleted();

  if (verbose) print(" sampling retained %d points\n", n);

  return true;
}