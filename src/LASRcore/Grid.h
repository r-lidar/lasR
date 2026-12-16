#ifndef GRID_H
#define GRID_H

#include "macros.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <vector>

struct Voxel
{
  int i, j, k;
  Voxel() : i(0), j(0), k(0) {}
  Voxel(int i, int j, int k) : i(i), j(j), k(k) {}
  size_t hash() const
  {
    // Create individual hashes for x and y
    size_t hashi = std::hash<int>{}(i);
    size_t hashj = std::hash<int>{}(j);
    size_t hashk = std::hash<int>{}(k);

    // Combine the individual hashes using a hash combiner
    size_t seed = 0;
    seed ^= hashi + 0x9e3779b9 + (seed << 6) + (seed >> 2);
    seed ^= hashj + 0x9e3779b9 + (seed << 6) + (seed >> 2);
    seed ^= hashk + 0x9e3779b9 + (seed << 6) + (seed >> 2);
    return seed;
  };
  bool operator==(const Voxel& other) const { return i == other.i && j == other.j && k == other.k; };
};

struct VoxelHash
{
  std::size_t operator()(const Voxel& voxel) const { return voxel.hash() ;}
};

// floor(q) for a position q expressed in cells from the origin of a grid, except that q is taken
// as an integer when it is one up to floating-point error. Grid origins are multiples of the
// resolution, so a chunk origin or a point on a cell edge gives an integer q; with a resolution
// that has no exact binary value (0.1, 1.2, 1.4...) it can come out just below that integer and a
// plain floor would land one cell off.
inline int floor_snapped(double q)
{
  const double r = std::round(q);
  return (std::fabs(q - r) < 1e-6) ? (int)r : (int)std::floor(q);
}

// Voxel grids of sampling_voxel(), sampling_poisson() and classify_with_ivf(). The bounds rmin, rmax
// of the bounding box are rounded on the grid of a resolution res > 0, and q is the position of a
// coordinate in voxels from rmin, e.g. (x - rmin)/res. The stages check res > 0: res = 0 gives NaN
// bounds, for which the count and the index below are undefined.

// Number of voxels between rmin and rmax, at least 1. (rmax - rmin)/res is an integer up to floating
// point error: it is rounded because a truncation can give one voxel less than needed. It is also at
// least floor(qmax) + 1, where qmax is the position of the maximum of the points computed like the
// positions given to voxel_index(): ROUNDANY() rounds half away from zero, so rmax == max for a
// negative max on the resolution grid, and the top point needs one more voxel to not be clamped into
// the voxel below (it would not be with the same points translated above 0). Returns 0 if the count
// does not fit in an int, for the stage to fail or to clamp it: clamping merges the voxels beyond
// into the last one.
inline int voxel_count(double rmin, double rmax, double res, double qmax)
{
  double n = std::max(std::round((rmax - rmin) / res), std::floor(qmax) + 1);
  if (n > INT_MAX) return 0;
  return (n >= 1) ? (int)n : 1; // n < 1 for an empty bounding box (min > max, no point)
}

// Voxel of position q. A point on a face of the bounding box can be a few ulps outside the rounded
// bounds: it is clamped into the edge voxel, so the index is in [0, count-1] for any finite q.
inline int voxel_index(double q, int count)
{
  return (int)std::clamp(std::floor(q), 0.0, count - 1.0);
}

// Voxel of coordinate x
inline int voxel_index(double x, double rmin, double res, int count)
{
  return voxel_index((x - rmin) / res, count);
}

// The geometry of Grid(xmin, ymin, xmax, ymax, res) without the Grid, whose number of cells is an int
// that wraps around above INT_MAX: counts in double and cells in 64 bits. Must stay identical to
// Grid::Grid() and Grid::cell_from_xy().
class LargeGrid
{
public:
  LargeGrid(double xmin, double ymin, double xmax, double ymax, double res) : res(res)
  {
    this->xmin = ROUNDANY(xmin - 0.5 * res, res);
    this->xmax = ROUNDANY(xmax - 0.5 * res, res) + res;
    this->ymin = ROUNDANY(ymin - 0.5 * res, res);
    this->ymax = ROUNDANY(ymax - 0.5 * res, res) + res;
    ncols = std::round((this->xmax-this->xmin)/res);
    nrows = std::round((this->ymax-this->ymin)/res);
  }

  // Number of cells, 0 for an empty bounding box (min > max, no point)
  double get_ncells() const { return std::max(0.0, ncols) * std::max(0.0, nrows); }

  // The cells can be numbered if the number of columns and of rows fit in an int
  bool valid() const { return ncols <= INT_MAX && nrows <= INT_MAX; }

  // Grid::cell_from_xy_clamped() in 64 bits
  int64_t cell_from_xy_clamped(double x, double y) const
  {
    x = std::clamp(x, xmin, xmax);
    y = std::clamp(y, ymin, ymax);
    int64_t col = floor_snapped((x - xmin) / res);
    int64_t row = floor_snapped((ymax - y) / res);
    if (y == ymin || row >= nrows) row = nrows-1;
    if (x == xmax || col >= ncols) col = ncols-1;
    return row * (int64_t)ncols + col;
  }

private:
  double xmin, ymin, xmax, ymax, res;
  double ncols, nrows;
};

// Number of cells of Grid(xmin, ymin, xmax, ymax, res), in double. For the stages that allocate one
// element per cell to check it before building the Grid.
inline double grid_ncells(double xmin, double ymin, double xmax, double ymax, double res)
{
  return LargeGrid(xmin, ymin, xmax, ymax, res).get_ncells();
}

class Grid
{
public:
  enum Contiguity {ROOK = 4, QUEEN = 8};

  Grid();
  Grid(double xmin, double ymin, double xmax, double ymax, double res);
  Grid(double xmin, double ymin, double xmax, double ymax, int nrows, int ncols);
  Grid(const Grid& grid);
  //Grid(const Grid& grid, int dissagregate);

  int cell_from_xy(double x, double y) const;
  // cell_from_xy() for a point of the bounding box the grid was built from: the rounded bounds of the
  // grid can be a few ulps inside the box, so the point is clamped into the grid and never gets -1
  inline int cell_from_xy_clamped(double x, double y) const { return cell_from_xy(std::clamp(x, xmin, xmax), std::clamp(y, ymin, ymax)); }
  inline int col_from_cell(int cell) const { return cell%ncols; }
  inline int row_from_cell(int cell) const { return std::floor(cell/ncols); }
  inline int cell_from_row_col(int row, int col) const { return row * ncols + col; }
  inline double x_from_col(int col) const { return ROUNDANY(xmin + ((col+0.5) * xres), 0.0001); };
  inline double y_from_row(int row) const { return ROUNDANY(ymax - ((row+0.5) * yres), 0.0001); };
  inline double x_from_cell(int cell) const { return x_from_col(col_from_cell(cell)); };
  inline double y_from_cell(int cell) const { return y_from_row(row_from_cell(cell)); };

  inline int get_ncells() const { return ncells; }
  inline int get_nrows() const { return nrows; }
  inline int get_ncols() const { return ncols; }
  inline double get_xmin() const { return xmin; }
  inline double get_ymin() const { return ymin; }
  inline double get_xmax() const { return xmax; }
  inline double get_ymax() const { return ymax; }
  inline double get_xres() const { return xres; }
  inline double get_yres() const { return yres; }

  std::vector<int> get_adjacent_cells(int cell, Contiguity n = QUEEN) const;
  std::vector<int> four_local_neighbours(double x, double y) const ;
  //std::vector<int> get_cells_dissagregated(int cell, int factor, float drop_buffer = 0) const;
  //std::vector<int> get_cells_dissagregated(const std::vector<int>& cells, int factor, float drop_buffer = 0) const;
  void get_cells(double xmin, double ymin, double xmax, double ymax, std::vector<int>& cell) const;
  //std::pair<double, double> get_cell_center(int cell) const;

protected:
  int ncols, nrows, ncells;
  double xmin,ymin,xmax,ymax;
  double xres, yres;

private:
};

/*class Grid3D : public Grid
{
  Grid3D(double xmin, double ymin, double zmin, double xmax, double ymax, double zmax, double res);
  Grid3D(double xmin, double ymin, double zmin, double xmax, double ymax, double zmax, int nrows, int ncols, int nlyrs);
  Grid3D(const Grid3D& grid);

  void get_cells(double xmin, double ymin, double zmin, double xmax, double ymax, double zmax, std::vector<int>& cell) const;

  int cell_from_xyz(double x, double y, double z) const;
  inline int col_from_cell(int cell) const { return cell % ncols; }
  inline int row_from_cell(int cell) const { return (cell / ncols) % nrows; }
  inline int lyr_from_cell(int cell) const { return cell / (ncols * nrows); }
  inline int cell_from_row_col_lyr(int row, int col, int lyr) const { return (lyr * nrows * ncols) + (row * ncols) + col; }
  inline double z_from_lyr(int lyr) const { return zmin + ((lyr + 0.5) * zres); }
  inline double z_from_cell(int cell) const { return z_from_lyr(lyr_from_cell(cell)); }


  inline int get_nlyrs() const { return nlyrs; }
  inline double get_zres() const { return zres; }

  int nlyrs;
  double zmin, zmax;
  double zres;
};*/

#endif //GRID_H
