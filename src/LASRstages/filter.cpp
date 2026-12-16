#include "filter.h"

bool LASRfilter::process(Point*& p)
{
  if (!pointfilter.filter(p))
    p->set_deleted();

  return true;
}

bool LASRfilter::process(PointCloud*& las)
{
  Point* p;
  while (las->read_point())
  {
    p = &las->point;
    process(p);
  }

  las->update_header();
  las->delete_deleted();

  return true;
}

bool LASRfiltergrid::set_parameters(const nlohmann::json& stage)
{
  res = stage.at("res");
  std::string op = stage.value("operator", "");

  this->op = MAX;
  if (op == "max") this->op = MAX;
  if (op == "min") this->op = MIN;

  if (res <= 0)
  {
    last_error = "res must be > 0";
    return false;
  }

  return true;
}

bool LASRfiltergrid::process(PointCloud*& las)
{
  if (grid_ncells(las->header->min_x, las->header->min_y, las->header->max_x, las->header->max_y, res) > INT_MAX)
  {
    last_error = "res is too small for the extent: more than 2^31 - 1 cells";
    return false;
  }
  Grid grid(las->header->min_x, las->header->min_y, las->header->max_x, las->header->max_y, res);
  std::vector<std::pair<double, unsigned int>> selected_points;
  selected_points.resize(grid.get_ncells());
  double v = (op == MIN) ? std::numeric_limits<double>::max() : -std::numeric_limits<double>::max();
  for (auto& seed : selected_points) seed.first = v;

  while (las->read_point())
  {
    if (pointfilter.filter(&las->point)) continue;

    double x = las->point.get_x();
    double y = las->point.get_y();
    double z = las->point.get_z();
    unsigned int id = las->current_point;
    int cell = grid.cell_from_xy_clamped(x,y);

    auto& p = selected_points[cell];

    bool pass = false;
    switch (op)
    {
    case MIN: pass = z < p.first; break;
    case MAX: pass = z > p.first; break;
    }

    if (pass)
    {
      p.first = z;
      p.second = id;
    }
  }

  std::vector<bool> keep(las->npoints, false);
  for (auto& p : selected_points) if (p.first != v) keep[p.second] = true;

  while (las->read_point())
  {
    if (!keep[las->current_point])
      las->point.set_deleted();
  }

  las->update_header();
  las->delete_deleted();

  return true;
}