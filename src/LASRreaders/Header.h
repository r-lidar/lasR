#ifndef HEADER_H
#define HEADER_H

#include "PointSchema.h"

#ifdef USING_GDAL
#include "CRS.h"
#endif

class VLR
{
public:
  unsigned short reserved;
  char user_id[16];
  unsigned short record_id;
  unsigned short record_length_after_header;
  char description[32];
  unsigned char* data;

  VLR();   // Default constructor
  VLR(const VLR& other); // Copy constructor
  VLR& operator=(const VLR& other);   // Copy assignment operator
  VLR(VLR&& other) noexcept; // Move constructor
  VLR& operator=(VLR&& other) noexcept; // Move assignment operator
  ~VLR(); // Destructor
};

class EVLR
{
public:
  unsigned short reserved;
  char user_id[16];
  unsigned short record_id;
  uint64_t record_length_after_header;
  char description[32];
  unsigned char* data;

  EVLR();   // Default constructor
  EVLR(const EVLR& other); // Copy constructor
  EVLR& operator=(const EVLR& other);   // Copy assignment operator
  EVLR(EVLR&& other) noexcept; // Move constructor
  EVLR& operator=(EVLR&& other) noexcept; // Move assignment operator
  ~EVLR(); // Destructor
};

class Header
{
public:
  // General purpose
  std::string signature;
  unsigned char version_major;
  unsigned char version_minor;

  // General purpose
  double max_x, min_x, max_y, min_y, max_z, min_z;
  bool spatial_index;
  uint64_t number_of_point_records;
  AttributeSchema schema;

  void set_crs(int);
  void set_crs(const std::string&);
  std::string get_wkt() const;

#ifdef USING_GDAL
  CRS crs;
#else
  int epsg = 0;
  std::string wkt;
#endif

  // LAS specifications only
  double x_scale_factor, y_scale_factor, z_scale_factor;
  double x_offset, y_offset, z_offset;
  double gpstime; // first point only
  unsigned char point_data_format;
  unsigned short file_creation_year, file_creation_day;
  bool adjusted_standard_gps_time;
  std::vector<VLR> vlrs;
  std::vector<EVLR> evlrs;

  // COPC specification only
  float copc_root_spacing = 0;
  std::vector<unsigned int> copc_points_per_level;
  std::vector<unsigned int> copc_voxels_per_level;

public:
  Header();
  void dump() const;
  inline double area() const { return (max_x-min_y)*(max_y-min_y); }
  inline double density() const { return (double)number_of_point_records/area(); }
  void add_attribute(const Attribute& attr);
  void add_vlr(const std::string& user_id, unsigned short record_id, const std::string& description, const unsigned char* data, unsigned short length);
  void add_evlr(const std::string& user_id, unsigned short record_id, const std::string& description, const unsigned char* data, uint64_t length);
  std::pair<unsigned short, unsigned short> gpstime_date() const;
};

#endif