#ifndef LASIO_H
#define LASIO_H

#include "Fileio.h"
#include "Header.h"
#include "PointSchema.h"

#include <string>
#include <vector>
#include <numeric>
#include <stdexcept>
#include <memory>

class LASreadOpener;
class LASwriteOpener;
class LASreader;
class LASwriter;
class LASheader;
class LASpoint;
class LazBlocks;

// The accessors that convert a LASpoint into a lasR Point. An accessor binds itself to the schema at
// its first use: each thread of the parallel decoder converts with its own copy.
struct LASaccessors
{
  AttributeAccessor intensity;
  AttributeAccessor returnnumber;
  AttributeAccessor numberofreturns;
  AttributeAccessor userdata;
  AttributeAccessor psid;
  AttributeAccessor classification;
  AttributeAccessor scanangle;
  AttributeAccessor gpstime;
  AttributeAccessor scannerchannel;
  AttributeAccessor red;
  AttributeAccessor green;
  AttributeAccessor blue;
  AttributeAccessor nir;
  AttributeAccessor eof_bit;
  AttributeAccessor scandirection_bit;
  AttributeAccessor withheld_bit;
  AttributeAccessor synthetic_bit;
  AttributeAccessor keypoint_bit;
  AttributeAccessor overlap_bit;
  std::vector<AttributeAccessor> extrabytes;

  void to_point(const LASpoint& lp, const LASheader& h, Point* p);
};

class LASio : public Fileio, private LASaccessors
{
public:
  LASio();
  ~LASio();
  void open(const std::string& file) override;
  void create(const std::string& file) override;
  void populate_header(Header* header, bool read_first_point = false) override;
  void init(const Header* header) override;
  bool read_point(Point* p) override;
  bool write_point(Point* p) override;
  void write_lax(const std::string& file, bool overwrite, bool embedded, IProgress* progress = nullptr);
  bool is_opened() override;
  void close() override;
  void reset_accessor() override;
  void set_copc_max_depth(int depth);
  void set_copc_density(int density);
  void set_copc_experimental(bool experimental) { copc_experimental = experimental; }
  int64_t p_count() override;
  bool seek(int64_t index);
  std::vector<uint64_t> chunk_starts();

  // Parallel decoding of the points (see LAZblocks.h)
  void set_threads(int n) override { nthreads = n; }
  const std::string& get_decoding() const { return decoding; } // "with n threads" or "sequentially: why", once a point is read

  // Tools
  static int get_point_data_record_length(int point_data_format, int num_extrabytes = 0);
  static int get_header_size(int minor_version);
  static int guess_point_data_format(bool has_gps, bool has_rgb, bool has_nir, bool has_overlap);

  // For lasr library only.
  bool query(const std::vector<std::string>& main_files,
             const std::vector<std::string>& neighbour_files,
             double xmin,
             double ymin,
             double xmax,
             double ymax,
             double buffer,
             bool circle,
             std::vector<std::string> filters);


private:
  LASreadOpener* lasreadopener;
  LASwriteOpener* laswriteopener;
  LASreader* lasreader;
  LASwriter* laswriter;
  LASheader* lasheader;
  LASpoint* point;

  std::vector<size_t> extrabytes_offsets;

  int copc_depth;
  int copc_density;
  bool copc_experimental;
  double copc_bbox[6];    // expected bounding box and number of points (experimental COPC writer)
  uint64_t copc_npoints;

  // Parallel decoding: started by the first read_point(), which gives the schema of the points
  void start_parallel(const AttributeSchema* schema);
  int nthreads;
  bool parallel_started;
  std::string decoding;
  std::unique_ptr<LazBlocks> blocks;
};


#endif
