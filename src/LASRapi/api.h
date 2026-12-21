#ifndef API_H
#define API_H

#include <string>
#include <unordered_map>
#include <vector>
#include <limits>
#include <list>
#include <thread>
#include <variant>
#include <nlohmann/json.hpp>

#ifdef _OPENMP
#include <omp.h>
#else
#define omp_get_num_threads() 1
#define omp_get_thread_num() 0
#define omp_get_max_threads() 1
#define omp_get_thread_limit() 1
#define omp_set_max_active_levels(x)
#endif

#ifdef USING_R
#include <R.h>
#include <Rinternals.h>
#endif

namespace api
{

// Return type for the execute() function depends on the API.
// - In the R API it returns a SEXP
// - In the Python API it returns a pair
// - If lasr is compiled as a standalone software it returns a bool
// Other APIs could return other types
#if defined(USING_R)
using ReturnType = SEXP;
#elif defined(USING_PYTHON)
using ReturnType = std::pair<bool, nlohmann::json>;
#else
using ReturnType = bool;
#endif


// Helper function for LASlib when reading LAS/LAZ files
void lasfilterusage();
void lastransformusage();
bool is_indexed(std::string);

// RAM tools
unsigned long long getAvailableRAM();
unsigned long long getTotalRAM();

// OpenMP tools
static int available_threads()
{
  #ifndef _OPENMP
    int hw = (int)std::thread::hardware_concurrency();
    return (hw > 0) ? hw : 1;
  #endif
  
  int max = omp_get_max_threads();
  int lim = omp_get_thread_limit();
  int n = (max < lim) ? max : lim;
  return n;
}

static bool has_omp_support()
{
  #ifdef _OPENMP
    return true;
  #else
    return false;
  #endif
}

// This is the return type for the function get_pipeline_info()
// - streamable: indicates whether the pipeline is streamable. If true, only one point
//   at a time is read and passed through the pipeline, and the entire point cloud
//   is not loaded into memory.
// - read_points: some pipelines have stages that do not require the point cloud to
//   be read. In such cases, we may not need to read the points at all (only the header).
//   For example, this applies to a pipeline consisting only of info() stages.
// - buffer: the buffer size required for each processed chunk. Each stage requests a size,
//   and the maximum is used. It can be 0 or more.
// - parallelizable: the pipeline may not be parallelizable (concurrent-files) if it
//   involves injected R code (R API only). It should always be true for other APIs
// - parallelized: the pipeline contains at least one stage with concurrent-points
//   parallelization.
// - use_rcapi: the pipeline contains at least one stage that uses R's C API (R API only). Should
//   be false for other APIs
struct PipelineInfo
{
  bool streamable;
  bool read_points;
  double buffer;
  bool parallelizable;
  bool parallelized;
  bool use_rcapi;
};

class Stage
{
public:
  using Value = std::variant<
    int,
    bool,
    double,
    std::string,
    std::vector<int>,
    std::vector<bool>,
    std::vector<double>,
    std::vector<std::string>>;

public:
  Stage(const std::string& algoname);

  void set(const std::string& key, const Value& value);
  bool has(const std::string& key) const;
  Value get(const std::string& key) const;
  nlohmann::json to_json() const;
  std::string get_name() const;
  std::string get_uid() const;
  std::string to_string() const;
  void set_raster() { raster = true;  matrix = false; vector = false; };
  void set_matrix() { raster = false; matrix = true;  vector = false;  };
  void set_vector() { raster = false; matrix = false; vector = true;  };
  bool is_raster() const { return raster; };
  bool is_matrix() const { return matrix; };
  bool is_vector() const { return vector; };

private:
  bool raster = false;
  bool matrix = false;
  bool vector = false;
  std::unordered_map<std::string, Value> attributes;

private:
  std::string generate_uid(int size = 8);
};

class Pipeline
{
public:
  Pipeline() = default;
  Pipeline(const Stage& s);

  Pipeline operator+(const Stage& s) const;
  Pipeline operator+(const Pipeline& other) const;
  Pipeline& operator+=(const Stage& s);
  Pipeline& operator+=(const Pipeline& other);
  Pipeline operator[](std::size_t index) const;

  void set_files(const std::vector<std::string>& files) { this->files = files; };
  void set_sequential_strategy();
  void set_concurrent_points_strategy(int ncores);
  void set_concurrent_files_strategy(int ncores);
  void set_nested_strategy(int ncores1, int ncores2);
  void set_verbose(bool b) { opt_verbose = b; };
  void set_buffer(double val) { opt_buffer = val; };
  void set_progress(bool b) { opt_progress = b; };
  void set_chunk(double val) { if(val> 0) opt_chunk = val; };
  void set_independent_files(bool b) { opt_independent_files = b; };
  void set_profile_file(const std::string& path) { opt_profiling_file = path; };
  void set_progress_file(const std::string& path) { opt_progress_file = path; };
  void set_log_file(const std::string& path) { opt_log_file = path; };
  void set_noprocess(const std::vector<bool>&);

  bool has_reader() const;
  bool has_catalog() const;

  std::string to_string() const;
  std::string write_json(const std::string& path = "") const;
  nlohmann::json generate_json() const;

  std::list<Stage>& get_stages() { return stages; };

private:
  std::list<Stage> stages;

  // Processing options
  std::vector<std::string> files;
  std::vector<int> opt_ncores = {1, 0};
  std::string opt_strategy  = "concurrent-points";
  double opt_buffer = 0;
  bool opt_progress = false;
  double opt_chunk = 0;
  bool opt_independent_files = false;
  bool opt_verbose = false;
  std::vector<bool> opt_noprocess;
  std::string opt_profiling_file = "";
  std::string opt_progress_file = "";
  std::string opt_log_file = "";
};

ReturnType execute(const std::string& config_file);
PipelineInfo pipeline_info(const std::string& config_file);

Pipeline add_attribute(std::string data_type, std::string name, std::string description, double scale = 1, double offset = 0);
Pipeline add_rgb();
Pipeline classify_with_sor(int k = 8, int m = 6, int classification = 18);
Pipeline classify_with_ipf(double r = 1.0, int n = 1, int classification = 18);
Pipeline classify_with_ivf(std::vector<double> res = {5,5,5}, int n = 6, int classification = 18, std::vector<std::string> filter = {""});
Pipeline classify_with_csf(bool slope_smooth = false, double class_threshold = 0.5, double cloth_resolution = 0.5, int rigidness = 1, int iterations = 500, double time_step = 0.65, int classification = 2L, std::vector<std::string> filter = {""});
Pipeline classify_with_ptd(double res = 10, double angle = 30, double distance = 2, double spacing = 0.25, int classification = 2, std::vector<std::string> filter = {""});
Pipeline geometry_features(int k, double r, std::string features = "", bool always_up = false);
Pipeline delete_points(std::vector<std::string> filter = {""});
Pipeline edit_attribute(std::vector<std::string> filter = {""}, std::string attribute = "", double value = 0);
Pipeline filter_with_grid(double res, std::string operation = "min", std::vector<std::string> filter = {""});
Pipeline focal(std::string connect_uid, double size, std::string fun = "mean", std::string ofile = "");
Pipeline hull(std::string ofile = "");
Pipeline hull_triangulation(std::string connect_uid, std::string ofile = "");
Pipeline info();
Pipeline load_raster(std::string file, int band = 1L);
Pipeline load_matrix(std::vector<double> matrix, bool check = true);
Pipeline local_maximum(double ws, double min_height = 2, std::vector<std::string> filter = {""}, std::string ofile = "", std::string use_attribute = "Z", bool record_attributes = false, std::string store_in_attribute = "", std::vector<double> ws_lut = {}, double ws_lut_min = 0, double ws_lut_step = 0.5);
Pipeline local_maximum_raster(std::string connect_uid, double ws, double min_height = 2, std::vector<std::string> filter = {""}, std::string ofile = "", std::vector<double> ws_lut = {}, double ws_lut_min = 0, double ws_lut_step = 0.5);
Pipeline pit_fill(std::string connect_uid, int lap_size = 3, double thr_lap = 0.1, double thr_spk = -0.1, int med_size = 3, int dil_radius = 0, std::string ofile = "");
Pipeline rasterize(double res, double window, std::vector<std::string> operators = {"max"}, std::vector<std::string> filter = {""}, std::string ofile = "", double default_value = -99999);
Pipeline rasterize_triangulation(std::string connect_uid, double res, std::string ofile = "");
Pipeline reader_coverage(std::vector<std::string> filter = {""}, std::string select = "*", int depth = -1);
Pipeline reader_circles(std::vector<double> xc, std::vector<double> yc, std::vector<double> r, std::vector<std::string> filter = {""}, std::string select = "*", int depth = -1);
Pipeline reader_rectangles(std::vector<double> xmin, std::vector<double> ymin, std::vector<double> xmax, std::vector<double> ymax, std::vector<std::string> filter = {""}, std::string select = "*", int depth = -1);
Pipeline region_growing(std::string connect_uid_raster, std::string connect_uid_seeds, double th_tree = 2, double th_seed = 0.45, double th_cr = 0.55, double max_cr = 20, std::string ofile = "");
Pipeline remove_attribute(std::string name);
Pipeline remove_attributes(std::vector<std::string> names);
Pipeline remove_rgb();
Pipeline keep_attributes(std::vector<std::string> names);
Pipeline set_crs_epsg(int epsg);
Pipeline set_crs_wkt(std::string wkt);
Pipeline transform_crs_epsg(int epsg);
Pipeline transform_crs_wkt(std::string wkt);
Pipeline sampling_voxel(double res = 2, std::vector<std::string> filter = {""}, std::string method = "random", int shuffle_size = std::numeric_limits<int>::max());
Pipeline sampling_pixel(double res = 2,  std::vector<std::string> filter = {""}, std::string method = "random", std::string use_attribute = "Z", int shuffle_size = std::numeric_limits<int>::max());
Pipeline sampling_poisson(double distance = 2,  std::vector<std::string> filter = {""}, int shuffle_size = std::numeric_limits<int>::max());
Pipeline spikefree(double res = 0.5, double freeze_distance = 0.5, double height_buffer = 0.5, std::vector<std::string> filter = {""}, std::string ofile = "");
Pipeline stop_if_outside(double xmin, double ymin, double xmax, double ymax);
Pipeline stop_if_chunk_id_below(int index);
Pipeline sort_points(bool spatial = true);
Pipeline summarise(double zwbin = 2, double iwbin = 50, std::vector<std::string> metrics = {},  std::vector<std::string> filter = {""});
Pipeline triangulate(double max_edge = 0, std::vector<std::string> filter = {""}, std::string ofile = "", std::string use_attribute = "Z");
Pipeline transform_with(std::string connect_uid, std::string operation = "-", std::string store_in_attribute = "", bool bilinear = true);
Pipeline write_las(std::string ofile, std::vector<std::string> filter = {""}, bool keep_buffer = false, unsigned char version = 0xFF, unsigned char pdrf = 0xFF);
Pipeline write_copc(std::string ofile, std::vector<std::string> filter = {""}, bool keep_buffer = false, int max_depth = -1, std::string density = "dense");
Pipeline write_pcd(std::string ofile, bool binary = true);
Pipeline write_cog(std::string connect_uid, std::string ofile, std::string resampling = "bilinear");
Pipeline write_vpc(std::string ofile, bool absolute_path = false, bool use_gpstime = false);
Pipeline write_lax(bool embedded = false, bool overwrite = false);

#ifdef USING_R
Pipeline aggregate(double res, int nmetrics, double window, std::string call_ptr, std::string env_ptr, std::vector<std::string> filter = {""}, std::string ofile = "");
Pipeline callback(std::string ptr, std::string args, std::string expose = "", bool drop_buffer = false, bool no_las_update = false);
Pipeline xptr();
#endif
} // namespace api

// These are not supposed to be exposed or not fully completed
namespace nonapi
{
api::Pipeline neighborhood_metrics(std::string connect_uid, std::vector<std::string> metrics, int k = 10, double r = 0, std::string ofile = "");
api::Pipeline nothing(bool read = false, bool stream = false, bool loop = false);
} // namespace api

#endif // API_H
