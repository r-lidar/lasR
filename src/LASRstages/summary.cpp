#include "summary.h"
#include "openmp.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>

LASRsummary::LASRsummary()
{
  npoints = 0;
  nsingle = 0;
  nwithheld = 0;
  nsynthetic = 0;
  area = 0;

  get_synthetic = AttributeAccessor("Synthetic");
  get_withheld = AttributeAccessor("Withheld");
  get_intensity = AttributeAccessor("Intensity");
  get_returnnumber = AttributeAccessor("ReturnNumber");
  get_classification = AttributeAccessor("Classification");
  get_number_of_returns = AttributeAccessor("NumberOfReturns");
}

bool LASRsummary::set_chunk(Chunk& chunk)
{
  Stage::set_chunk(chunk);

  // Accumulate the area of each chunk's core extent (buffer excluded) to get
  // the area of the coverage. Used to derive point and pulse density
  // (npoints / area). For files and rectangular queries this is the sum of the
  // bounding boxes, like lidR's density(LAScatalog). For a circular query only
  // the points selected by inside_buffer() in process() are counted: the points
  // of the extent that lie within the disc of radius r = w/2 (half the width of
  // the extent) centred on the extent. The area is therefore the area of that
  // disc intersected with the extent, not the area of the extent. For a query
  // within the coverage the extent is the bounding square of the circle and
  // this is the disc area pi * r^2. For a query crossing the coverage edge the
  // extent is clipped to the coverage: if h >= w the whole disc of radius w/2
  // lies in the extent (pi * r^2), otherwise (clipped in y) the region is the
  // strip of that disc of half-height h/2, symmetric about its centre. An
  // extent can also be inverted when a query lies outside the coverage but
  // within the buffer: it selects no point and adds no area.
  const double pi = 3.14159265358979323846;
  double w = std::max(0.0, xmax - xmin);
  double h = std::max(0.0, ymax - ymin);

  if (chunk.shape == ShapeType::CIRCLE)
  {
    double r = w / 2;
    if (w > 0 && h > 0)
    {
      if (h >= w)
      {
        area += pi * r * r;
      }
      else
      {
        // Area of the disc between y = -a and y = +a, with a < r
        double a = h / 2;
        area += 2 * (a * std::sqrt(r * r - a * a) + r * r * std::asin(a / r));
      }
    }
  }
  else
  {
    area += w * h;
  }

  // Each processed chunk owns one row of metrics, even if the pipeline stops before this stage
  // because a previous stage removed all the points (#249). The row is initialized here with
  // missing values (count = 0) and replaced in process() if there are points to compute metrics.
  if (metrics_engine.active())
  {
    chunk_ids.push_back(chunk.id);
    for (int i = 0 ; i < metrics_engine.size() ; i++)
    {
      const std::string& name = metrics_engine.get_name(i);
      bool is_count = name == "count" || (name.size() > 6 && name.compare(name.size() - 6, 6, "_count") == 0);
      metrics[name].push_back(is_count ? 0.0f : std::numeric_limits<float>::quiet_NaN());
    }
  }

  return true;
}

bool LASRsummary::set_parameters(const nlohmann::json& stage)
{
  zwbin = stage.value("zwbin", 2.0);
  iwbin = stage.value("iwbin", 50.0);

  std::vector<std::string> metrics;
  if (stage.contains("metrics")) metrics = get_vector<std::string>(stage.at("metrics"));

  if (!metrics_engine.parse(metrics, false)) return false;

  return true;
}

bool LASRsummary::process(Point*& p)
{
  if (p->get_deleted()) return true;
  if (pointfilter.filter(p)) return true;
  if (p->inside_buffer(xmin, ymin, xmax, ymax, circular)) return true; // avoid counting buffer points

  npoints++;
  npoints_per_return[get_returnnumber(p)]++;
  npoints_per_class[get_classification(p)]++;

  if (get_number_of_returns(p) == 1) nsingle++;
  if (get_synthetic(p) == 1) nsynthetic++;
  if (get_withheld(p) == 1) nwithheld++;

  //(p->get_scan_direction_flag() == 0) ? npoints_per_sdf.first++ : npoints_per_sdf.second++;

  // Calculate Bin Indices (Integer keys)
  // We divide by width and round to find which "bucket" the point falls into.
  int z_idx = static_cast<int>(std::floor(p->get_z() / zwbin));
  int i_idx = static_cast<int>(std::floor(get_intensity(p) / iwbin));
  zhistogram[z_idx]++;
  ihistogram[i_idx]++;

  if (metrics_engine.active())  cloud.push_back(*p);

  return true;
}

bool LASRsummary::process(PointCloud*& las)
{
  reset_accessors();

  metrics_engine.reset();

  Point* p;
  while (las->read_point())
  {
    p = &las->point;
    process(p);
  }

  if (metrics_engine.active())
  {
    // Replace the placeholder row created in set_chunk(). An empty chunk keeps missing values.
    if (!cloud.empty())
    {
      for (int i = 0 ; i < metrics_engine.size() ; i++)
      {
        const std::string& name = metrics_engine.get_name(i);
        metrics[name].back() = metrics_engine.get_metric(i, cloud);
      }
    }

    cloud.clear();
  }

  return true;
}

void LASRsummary::merge(const Stage* other)
{
  const LASRsummary* o = dynamic_cast<const LASRsummary*>(other);

  npoints += o->npoints;
  nsingle += o->nsingle;
  nwithheld += o->nwithheld;
  nsynthetic += o->nsynthetic;
  area += o->area;

  merge_maps(npoints_per_return, o->npoints_per_return);
  merge_maps(npoints_per_class, o->npoints_per_class);
  merge_maps(npoints_per_sdf, o->npoints_per_sdf);
  merge_maps(zhistogram, o->zhistogram);
  merge_maps(ihistogram, o->ihistogram);

  if (metrics_engine.active())
  {
    chunk_ids.insert(chunk_ids.end(), o->chunk_ids.begin(), o->chunk_ids.end());
    for (const auto& pair : o->metrics)
    {
      const std::string& key = pair.first;
      const std::vector<float>& vec = pair.second;
      metrics[key].insert(metrics[key].end(), vec.begin(), vec.end());
    }
  }
}

void LASRsummary::sort(const std::vector<int>&)
{
  // The engine's order does not match the rows when a chunk stops before this stage (#249).
  // Each row knows its chunk id: sort by chunk id.
  std::vector<size_t> idx(chunk_ids.size());
  std::iota(idx.begin(), idx.end(), 0);
  std::stable_sort(idx.begin(), idx.end(), [this](size_t a, size_t b) { return chunk_ids[a] < chunk_ids[b]; });

  for (auto& pair : metrics)
  {
    std::vector<float> ordered(idx.size());
    for (size_t i = 0 ; i < idx.size() ; i++) ordered[i] = pair.second[idx[i]];
    pair.second.swap(ordered);
  }

  std::vector<int> ordered_ids(idx.size());
  for (size_t i = 0 ; i < idx.size() ; i++) ordered_ids[i] = chunk_ids[idx[i]];
  chunk_ids.swap(ordered_ids);
}

void LASRsummary::merge_maps(std::map<int, uint64_t>& map1, const std::map<int, uint64_t>& map2)
{
  for (const auto& pair : map2)
  {
    int key = pair.first;
    int value = pair.second;
    map1[key] += value;
  }
}

#ifdef USING_R

SEXP LASRsummary::to_R()
{
  bool use_metrics = metrics_engine.active();

  int n = 13;
  if (use_metrics) n++;

  // Create a list
  SEXP list = PROTECT(Rf_allocVector(VECSXP, n)); nsexpprotected++;

  // Create a character vector for the names
  SEXP names = PROTECT(Rf_allocVector(STRSXP, n)); nsexpprotected++;
  SET_STRING_ELT(names, 0, Rf_mkChar("npoints"));
  SET_STRING_ELT(names, 1, Rf_mkChar("nsingle"));
  SET_STRING_ELT(names, 2, Rf_mkChar("nwithheld"));
  SET_STRING_ELT(names, 3, Rf_mkChar("nsynthetic"));
  SET_STRING_ELT(names, 4, Rf_mkChar("npoints_per_return"));
  SET_STRING_ELT(names, 5, Rf_mkChar("npoints_per_class"));
  SET_STRING_ELT(names, 6, Rf_mkChar("z_histogram"));
  SET_STRING_ELT(names, 7, Rf_mkChar("i_histogram"));
  SET_STRING_ELT(names, 8, Rf_mkChar("crs"));
  SET_STRING_ELT(names, 9, Rf_mkChar("epsg"));
  SET_STRING_ELT(names, 10, Rf_mkChar("area"));
  SET_STRING_ELT(names, 11, Rf_mkChar("density"));
  SET_STRING_ELT(names, 12, Rf_mkChar("pulse_density"));
  if (use_metrics) SET_STRING_ELT(names, 13, Rf_mkChar("metrics"));
  Rf_setAttrib(list, R_NamesSymbol, names);

  // BASIC STATS

  SEXP R_npoints = PROTECT(Rf_ScalarReal((double)npoints)); nsexpprotected++;
  SEXP R_nsingle = PROTECT(Rf_ScalarReal((double)nsingle)); nsexpprotected++;
  SEXP R_nwithheld = PROTECT(Rf_ScalarReal((double)nwithheld)); nsexpprotected++;
  SEXP R_nsynthetic = PROTECT(Rf_ScalarReal((double)nsynthetic)); nsexpprotected++;

  // NPOINTS PER <X>

  SEXP R_npoints_per_return = PROTECT(Rf_allocVector(REALSXP, npoints_per_return.size())); nsexpprotected++;
  SEXP R_npoints_per_return_names = PROTECT(Rf_allocVector(STRSXP, npoints_per_return.size())); nsexpprotected++;
  for (size_t i = 0 ; i < npoints_per_return.size() ; i++)
  {
    auto it = npoints_per_return.begin();
    std::advance(it, i);
    std::string num = std::to_string(it->first);
    REAL(R_npoints_per_return)[i] = (double)it->second;
    SET_STRING_ELT(R_npoints_per_return_names, i, Rf_mkChar(num.c_str()));
  }
  Rf_setAttrib(R_npoints_per_return, R_NamesSymbol, R_npoints_per_return_names);

  SEXP R_npoints_per_class = PROTECT(Rf_allocVector(REALSXP, npoints_per_class.size())); nsexpprotected++;
  SEXP R_npoints_per_class_names = PROTECT(Rf_allocVector(STRSXP, npoints_per_class.size())); nsexpprotected++;
  for (size_t i = 0 ; i < npoints_per_class.size() ; i++)
  {
    auto it = npoints_per_class.begin();
    std::advance(it, i);
    std::string num = std::to_string(it->first);
    REAL(R_npoints_per_class)[i] = (double)it->second;
    SET_STRING_ELT(R_npoints_per_class_names, i, Rf_mkChar(num.c_str()));
  }
  Rf_setAttrib(R_npoints_per_class, R_NamesSymbol, R_npoints_per_class_names);

  // HISTOGRAMS

  int hmin, hmax, nbins;

  if (zhistogram.size() > 1)
  {
    hmin = zhistogram.begin()->first;
    hmax = (--zhistogram.end())->first;
    nbins = (hmax-hmin+1);
  }
  else
  {
    hmin = zhistogram.begin()->first;
    hmax = hmin;
    nbins = 1;
  }
  SEXP R_zhistogram = PROTECT(Rf_allocVector(REALSXP, nbins)); nsexpprotected++;
  SEXP R_zhistogram_names = PROTECT(Rf_allocVector(STRSXP, nbins)); nsexpprotected++;
  for (auto i = 0 ; i < nbins ; i++)
  {
    int key = hmin + i;
    std::string num = std::to_string(key*zwbin);
    SET_STRING_ELT(R_zhistogram_names, i, Rf_mkChar(num.c_str()));
    if (zhistogram.find(key) != zhistogram.end())
      REAL(R_zhistogram)[i] = (double)zhistogram[key];
    else
      REAL(R_zhistogram)[i] = 0;
  }
  Rf_setAttrib(R_zhistogram, R_NamesSymbol, R_zhistogram_names);

  if (ihistogram.size() > 1)
  {
    hmin = ihistogram.begin()->first;
    hmax = (--ihistogram.end())->first;
    nbins = (hmax-hmin+1);
  }
  else
  {
    hmin = ihistogram.begin()->first;
    hmax = hmin;
    nbins = 1;
  }
  SEXP R_ihistogram = PROTECT(Rf_allocVector(REALSXP, nbins)); nsexpprotected++;
  SEXP R_ihistogram_names = PROTECT(Rf_allocVector(STRSXP, nbins)); nsexpprotected++;
  for (auto i = 0 ; i < nbins ; i++)
  {
    int key = hmin + i;
    std::string num = std::to_string(key*iwbin);
    SET_STRING_ELT(R_ihistogram_names, i, Rf_mkChar(num.c_str()));
    if (ihistogram.find(key) != ihistogram.end())
      REAL(R_ihistogram)[i] = (double)ihistogram[key];
    else
      REAL(R_ihistogram)[i] = 0;
  }
  Rf_setAttrib(R_ihistogram, R_NamesSymbol, R_ihistogram_names);

  // CRS

  std::string wkt = crs.get_wkt();
  SEXP R_wkt = PROTECT(Rf_allocVector(STRSXP, 1)); nsexpprotected++;
  SET_STRING_ELT(R_wkt, 0, Rf_mkCharLen(wkt.c_str(), wkt.length()));

  SEXP R_epsg = PROTECT(Rf_ScalarInteger(crs.get_epsg())); nsexpprotected++;

  // DENSITY
  // Point density = npoints / area. Pulse density = first returns / area,
  // where the first-return count (ReturnNumber == 1) is the number of pulses.

  uint64_t first_returns = npoints_per_return.count(1) ? npoints_per_return.at(1) : 0;
  double density = (area > 0) ? (double)npoints / area : 0;
  double pulse_density = (area > 0) ? (double)first_returns / area : 0;

  SEXP R_area = PROTECT(Rf_ScalarReal(area)); nsexpprotected++;
  SEXP R_density = PROTECT(Rf_ScalarReal(density)); nsexpprotected++;
  SEXP R_pulse_density = PROTECT(Rf_ScalarReal(pulse_density)); nsexpprotected++;

  // Assign the elements to the list
  SET_VECTOR_ELT(list, 0, R_npoints);
  SET_VECTOR_ELT(list, 1, R_nsingle);
  SET_VECTOR_ELT(list, 2, R_nwithheld);
  SET_VECTOR_ELT(list, 3, R_nsynthetic);
  SET_VECTOR_ELT(list, 4, R_npoints_per_return);
  SET_VECTOR_ELT(list, 5, R_npoints_per_class);
  SET_VECTOR_ELT(list, 6, R_zhistogram);
  SET_VECTOR_ELT(list, 7, R_ihistogram);
  SET_VECTOR_ELT(list, 8, R_wkt);
  SET_VECTOR_ELT(list, 9, R_epsg);
  SET_VECTOR_ELT(list, 10, R_area);
  SET_VECTOR_ELT(list, 11, R_density);
  SET_VECTOR_ELT(list, 12, R_pulse_density);

  // Metrics

  if (use_metrics)
  {
    int ncols = metrics.size();
    int nrows = metrics.begin()->second.size();

    SEXP df = PROTECT(Rf_allocVector(VECSXP, ncols)); nsexpprotected++;
    SEXP colnames = PROTECT(Rf_allocVector(STRSXP, ncols)); nsexpprotected++;

    int colIdx = 0;
    for (const auto& kv : metrics)
    {
      const std::string& name = kv.first;
      const std::vector<float>& data = kv.second;

      SEXP vec = PROTECT(Rf_allocVector(REALSXP, nrows)); nsexpprotected++;
      for (int i = 0; i < nrows; ++i) {  REAL(vec)[i] = std::isnan(data[i]) ? NA_REAL : data[i]; }

      SET_STRING_ELT(colnames, colIdx, Rf_mkChar(name.c_str()));
      SET_VECTOR_ELT(df, colIdx, vec);

      colIdx++;
    }

    Rf_setAttrib(df, R_ClassSymbol, Rf_ScalarString(Rf_mkChar("data.frame")));
    Rf_setAttrib(df, R_NamesSymbol, colnames);

    // Name the rows (see https://stackoverflow.com/questions/37069149/creating-a-r-data-frame-in-c-c)
    SEXP rnms = PROTECT(Rf_allocVector(INTSXP, 2)); nsexpprotected++;
    INTEGER(rnms)[0] = NA_INTEGER;
    INTEGER(rnms)[1] = -nrows;
    Rf_setAttrib(df, R_RowNamesSymbol, rnms);

    SET_VECTOR_ELT(list, 13, df);
  }

  return list;
}

#endif

nlohmann::json LASRsummary::to_json() const
{
  nlohmann::json data;

  bool use_metrics = metrics_engine.active();

  // Add basic stats
  data["npoints"] = npoints;
  data["nsingle"] = nsingle;
  data["nwithheld"] = nwithheld;
  data["nsynthetic"] = nsynthetic;

  // Convert maps to JSON objects
  data["npoints_per_return"] = nlohmann::json(npoints_per_return);
  data["npoints_per_class"] = nlohmann::json(npoints_per_class);

  // Convert zhistogram and ihistogram to JSON arrays
  data["z_histogram"] = nlohmann::json::array();
  for (const auto& [key, value] : zhistogram) {
    data["z_histogram"].push_back({{"bin", key}, {"count", value}});
  }

  data["i_histogram"] = nlohmann::json::array();
  for (const auto& [key, value] : ihistogram) {
    data["i_histogram"].push_back({{"bin", key}, {"count", value}});
  }

  // Add CRS details as a nested object
  nlohmann::json crs_obj;
  crs_obj["wkt"] = crs.get_wkt();
  crs_obj["epsg"] = crs.get_epsg();
  data["crs"] = crs_obj;

  // Density: point density = npoints / area; pulse density = first returns
  // (ReturnNumber == 1) / area.
  uint64_t first_returns = npoints_per_return.count(1) ? npoints_per_return.at(1) : 0;
  data["area"] = area;
  data["density"] = (area > 0) ? (double)npoints / area : 0;
  data["pulse_density"] = (area > 0) ? (double)first_returns / area : 0;

  // Add metrics if active
  if (use_metrics) {
    nlohmann::json metricsJson;
    for (const auto& [metricName, values] : metrics) {
      metricsJson[metricName] = values;
    }
    data["metrics"] = metricsJson;
  }

  // Return the data wrapped with the stage name (following same pattern as other stages)
  return {{"summary", data}};
}

void LASRsummary::reset_accessors()
{
  get_withheld.reset();
  get_synthetic.reset();
  get_intensity.reset();
  get_returnnumber.reset();
  get_classification.reset();
  get_number_of_returns.reset();
}

