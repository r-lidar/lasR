#include "LASio.h"
#include "LAZblocks.h"
#include "COPCwriter.h"

#include <algorithm>
#include "lasreader.hpp"
#include "lasreader_las.hpp"
#include "laswriter.hpp"
#include "laszip_decompress_selective_v3.hpp"
#include "lasindex.hpp"
#include "lasquadtree.hpp"

#include <cstring>
#include <string>

// Splits a LAStools command line on spaces and parses it with LASreadOpener::parse(), as the
// former LASreadOpener::parse_str() did. LASlib reports an invalid option by throwing (see byebye()).
static void parse_lastools_options(LASreadOpener* lasreadopener, std::string& str)
{
  std::vector<char*> argv(1, nullptr); // argv[0] is the program name, never read
  size_t len = str.size();
  size_t p = 0;
  while (p < len)
  {
    while (p < len && str[p] == ' ') p++;
    if (p < len)
    {
      argv.push_back(&str[p]);
      while (p < len && str[p] != ' ') p++;
      if (p < len) str[p] = '\0';
      p++;
    }
  }

  lasreadopener->parse((int)argv.size(), argv.data());
}

#define EPSILON 1e-9

LASio::LASio()
{
  lasreadopener = nullptr;
  laswriteopener = nullptr;
  lasreader = nullptr;
  lasheader = nullptr;
  laswriter = nullptr;
  point = nullptr;

  nthreads = 1;
  parallel_started = false;

  intensity = AttributeAccessor("Intensity");
  returnnumber = AttributeAccessor("ReturnNumber");
  numberofreturns = AttributeAccessor("NumberOfReturns");
  userdata = AttributeAccessor("UserData");
  classification = AttributeAccessor("Classification");
  psid = AttributeAccessor("PointSourceID");
  scanangle = AttributeAccessor("ScanAngle");
  gpstime = AttributeAccessor("gpstime");
  scannerchannel = AttributeAccessor("ScannerChannel");
  red = AttributeAccessor("R");
  green = AttributeAccessor("G");
  blue = AttributeAccessor("B");
  nir = AttributeAccessor("NIR");
  eof_bit = AttributeAccessor("EdgeOfFlightline");
  scandirection_bit = AttributeAccessor("ScanDirectionFlag");
  withheld_bit = AttributeAccessor("Withheld");
  synthetic_bit = AttributeAccessor("Synthetic");
  keypoint_bit = AttributeAccessor("Keypoint");
  overlap_bit = AttributeAccessor("Overlap");

  copc_depth = -1;
  copc_density = 256;
  copc_experimental = false;
}

LASio::~LASio()
{
  try { close(); } catch (...) {} // A destructor must not throw: LASlib throws its errors (see byebye())
}

bool LASio::query(const std::vector<std::string>& main_files, const std::vector<std::string>& neighbour_files, double xmin, double ymin, double xmax, double ymax, double buffer, bool circle, std::vector<std::string> filters)
{
  if (laswriter)
    throw std::logic_error("Internal error. This interface has been created as a writer"); // # nocov

  // Keep only LASlib string that start with - (e.g. -drop_z_above 50) and drop condition
  // like Z > 50
  std::string sfilter;
  for (const auto& filter : filters)
  {
    // Trim leading spaces
    size_t start = filter.find_first_not_of(" \t");
    std::string trimmed = (start == std::string::npos) ? "" : filter.substr(start);

    // Check if the trimmed string starts with '-'
    if (!trimmed.empty() && trimmed[0] == '-')
    {
      // Translate unified -depth to LASlib's -max_depth for COPC
      if (trimmed.compare(0, 7, "-depth ") == 0)
        trimmed = "-max_depth " + trimmed.substr(7);

      sfilter += trimmed + " ";
    }
  }

  //print("LASlib filters = '%s'\n", sfilter.c_str());

  // The openner must survive to the reader otherwise there are some pointer invalidation.
  lasreadopener = new LASreadOpener;
  lasreadopener->set_merged(true);
  lasreadopener->set_stored(false);
  //lasreadopener->set_populate_header(true);
  //lasreadopener->set_buffer_size(buffer);
  parse_lastools_options(lasreadopener, sfilter);
  lasreadopener->set_copc_stream_ordered_by_chunk();

  for (auto& file : main_files) lasreadopener->add_file_name(file.c_str(), TRUE);
  for (auto& file : neighbour_files) lasreadopener->add_file_name(file.c_str(), TRUE);

  if (circle)
    lasreadopener->set_inside_circle((xmin+xmax)/2, (ymin+ymax)/2,  (xmax-xmin)/2 + buffer + EPSILON);
  else
    lasreadopener->set_inside_rectangle(xmin - buffer - EPSILON, ymin - buffer - EPSILON, xmax + buffer + EPSILON, ymax + buffer + EPSILON);

  lasreader = lasreadopener->open();

  if (!lasreader)
    throw std::runtime_error("LASlib internal error. Cannot open LASreader with " + main_files[0]);

  // This fixes a bug in LASlib when using LASreaderMerged. If we use LASreaderMerged the
  // attributer of the point is nullptr. This prevent extrabyte from being read since the
  // points believe it has 0 extrabytes. But the header is correct and the memory layout is
  // correct as well. So we can force the header to becomes the attributer of the point.
  // TODO: fix in LASlib
  if (lasreadopener->get_file_name_number() > 1)
  {
    LASattributer* lasattributer = static_cast<LASattributer*>(&lasreader->header);
    lasreader->point.attributer = lasattributer;
  }

  if (buffer == 0)
  {
    lasreader->header.clean_lasoriginal();
  }

  lasheader = &lasreader->header;

  // We did not use LASreaderBuffered so we build a LASvlr_lasoriginal by hand.
  /*if (buffer > 0)
   {
   lasheader->set_lasoriginal();
   memset((void*)lasheader->vlr_lasoriginal, 0, sizeof(LASvlr_lasoriginal));
   lasheader->vlr_lasoriginal->min_x = xmin;
   lasheader->vlr_lasoriginal->min_y = ymin;
   lasheader->vlr_lasoriginal->max_x = xmax;
   lasheader->vlr_lasoriginal->max_y = ymax;
   }*/

  return true;
}

void LASio::open(const std::string& file)
{
  if (lasheader != nullptr)
    throw std::logic_error("Internal error. LASheader already initialized."); // # nocov

  if (laswriter)
    throw std::logic_error("Internal error. This interface has been created as a writer"); // # nocov

  lasreadopener = new LASreadOpener;
  lasreadopener->add_file_name(file.c_str());
  lasreadopener->set_copc_stream_ordered_by_chunk();
  lasreader = lasreadopener->open();

  if (!lasreader)
    throw std::runtime_error("LASlib internal error. Cannot open LASreader with " + file);
}

void LASio::create(const std::string& file)
{
  if (lasheader == nullptr)
    throw std::logic_error("Internal error. LASheader not initialized."); // # nocov

  if (lasreader)
    throw std::logic_error("Internal error. This interface has been created as a reader"); // # nocov

  laswriteopener = new LASwriteOpener;
  laswriteopener->set_file_name(file.c_str());

  if (copc_experimental && laswriteopener->get_format() == LAS_TOOLS_FORMAT_COPC)
  {
    COPCwriter* copcwriter = new COPCwriter(copc_bbox[0], copc_bbox[1], copc_bbox[2], copc_bbox[3], copc_bbox[4], copc_bbox[5], copc_npoints);
    if (copcwriter->open(file.c_str(), lasheader)) laswriter = copcwriter; else delete copcwriter;
  }
  else
  {
    laswriter = laswriteopener->open(lasheader);
  }

  if (!laswriter)
    throw std::runtime_error("LASlib internal error. Cannot open LASwriter."); // # nocov

  laswriter->set_copc_depth(copc_depth);
  if (copc_density <= 64)
    laswriter->set_copc_sparse();
  else if ((copc_density > 64) && (copc_density <= 128))
    laswriter->set_copc_normal();
  else
    laswriter->set_copc_dense();

}

void LASio::populate_header(Header* header, bool read_first_point)
{
  if (lasreader == nullptr)
    throw std::logic_error("Internal error. LASreader not initialized."); // # nocov

  reset_accessor();

  header->signature = "LASF";
  header->version_major = lasreader->header.version_major;
  header->version_minor = lasreader->header.version_minor;
  header->point_data_format = lasreader->header.point_data_format;

  header->min_x = lasreader->header.min_x;
  header->max_x = lasreader->header.max_x;
  header->min_y = lasreader->header.min_y;
  header->max_y = lasreader->header.max_y;
  header->min_z = lasreader->header.min_z;
  header->max_z = lasreader->header.max_z;
  header->number_of_point_records = std::max(static_cast<U64>(lasreader->header.number_of_point_records), lasreader->header.extended_number_of_point_records);
  header->x_offset = lasreader->header.x_offset;
  header->y_offset = lasreader->header.y_offset;
  header->z_offset = lasreader->header.z_offset;
  header->x_scale_factor = lasreader->header.x_scale_factor;
  header->y_scale_factor = lasreader->header.y_scale_factor;
  header->z_scale_factor = lasreader->header.z_scale_factor;
  header->file_creation_year = lasreader->header.file_creation_year;
  header->file_creation_day = lasreader->header.file_creation_day;
  header->adjusted_standard_gps_time = lasreader->header.get_global_encoding_bit(0) == true;

  header->schema.add_attribute("flags", AttributeType::UINT8, 1, 0, "Internal 8-bit mask reserved for lasR core engine");
  header->schema.add_attribute("X", AttributeType::INT32, header->x_scale_factor, header->x_offset, "X coordinate");
  header->schema.add_attribute("Y", AttributeType::INT32, header->y_scale_factor, header->y_offset, "Y coordinate");
  header->schema.add_attribute("Z", AttributeType::INT32, header->z_scale_factor, header->z_offset, "Z coordinate");
  header->schema.add_attribute("Intensity", AttributeType::UINT16, 1, 0, "Pulse return magnitude");
  header->schema.add_attribute("ReturnNumber", AttributeType::UINT8, 1, 0, "Pulse return number for a given output pulse");
  header->schema.add_attribute("NumberOfReturns", AttributeType::UINT8, 1, 0, "Total number of returns for a given pulse");
  header->schema.add_attribute("Classification", AttributeType::UINT8, 1, 0, "The 'class' attributes of a point");
  header->schema.add_attribute("UserData", AttributeType::UINT8, 1, 0, "Used at the user’s discretion");
  header->schema.add_attribute("PointSourceID", AttributeType::INT16, 1, 0, "Source from which this point originated");

  if (lasreader->point.extended_point_type)
  {
    header->schema.add_attribute("ScanAngle", AttributeType::FLOAT, 1, 0, "Angle at which the laser point was output");
    header->schema.add_attribute("ScannerChannel", AttributeType::UINT8, 1, 0, "Channel (scanner head) of a multi-channel system");
  }
  else
  {
    header->schema.add_attribute("ScanAngle", AttributeType::INT8, 1, 0, "Rounded angle at which the laser point was output");
  }

  if (lasreader->point.have_gps_time)
  {
    header->schema.add_attribute("gpstime", AttributeType::DOUBLE, 1, 0, "Time tag value at which the point was observed");
  }

  if (lasreader->point.have_rgb)
  {
    header->schema.add_attribute("R", AttributeType::UINT16, 1, 0, "Red image channel");
    header->schema.add_attribute("G", AttributeType::UINT16, 1, 0, "Green image channel");
    header->schema.add_attribute("B", AttributeType::UINT16, 1, 0, "Blue image channel");
  }

  if (lasreader->point.have_nir)
  {
    header->schema.add_attribute("NIR", AttributeType::UINT16, 1, 0, "Near infrared channel value");
  }

  // #117: Some files have a malformed Extra Bytes VLR that declares more extra-byte
  // attributes than the point record length actually reserves. LASlib then leaves the
  // point's extra_bytes buffer unallocated (or shorter than declared) while
  // number_attributes > 0, so reading those attributes dereferences null/out-of-bounds
  // memory and segfaults. Detect it once here; read_point() skips the unbacked
  // attributes and leaves them at 0 (the behaviour CloudCompare exhibits).
  if (lasreader->header.number_attributes > 0 &&
      lasreader->point.extra_bytes_number < lasreader->header.get_attributes_size())
  {
    LASMessage(LAS_WARNING, "Malformed file: the Extra Bytes VLR declares %d byte(s) of extra attributes but each point record only reserves %d. Unbacked extra attributes are read as 0.",
               (int)lasreader->header.get_attributes_size(), (int)lasreader->point.extra_bytes_number);
  }

  for (int i = 0 ; i < lasreader->header.number_attributes ; i++)
  {
    std::string name(lasreader->header.attributes[i].name);
    std::string description(lasreader->header.attributes[i].description);
    int data_type = lasreader->header.attributes[i].data_type;
    if (data_type == 0 || data_type > 10) continue; // Don't read raw bytes and deprecated types
    AttributeType type = static_cast<AttributeType>(data_type);
    double scale = lasreader->header.attributes[i].has_scale() ? lasreader->header.attributes[i].scale[0] : 1.0;
    double offset = lasreader->header.attributes[i].has_offset() ? lasreader->header.attributes[i].offset[0] : 0.0;
    header->schema.add_attribute(name, type, scale, offset, description);
    extrabytes.push_back(AttributeAccessor(name));
  }

  header->schema.add_attribute("EdgeOfFlightline", AttributeType::BIT, 1, 0, "Set when the point is at the end of a scan");
  header->schema.add_attribute("ScanDirectionFlag", AttributeType::BIT, 1, 0, "Direction in which the scanner mirror was traveling ");
  header->schema.add_attribute("Synthetic", AttributeType::BIT, 1, 0, "Point created by a technique other than direct observation");
  header->schema.add_attribute("Keypoint", AttributeType::BIT, 1, 0, "Point is considered to be a model key-point");
  header->schema.add_attribute("Withheld", AttributeType::BIT, 1, 0, "Point is supposed to be deleted)");

  if (lasreader->point.extended_point_type)
    header->schema.add_attribute("Overlap", AttributeType::BIT, 1, 0, "If set, point is within an overlap region of 2+ swaths");

  if (lasreader->header.vlr_geo_keys)
  {
    for (int j = 0; j < lasreader->header.vlr_geo_keys->number_of_keys; j++)
    {
      if (lasreader->header.vlr_geo_key_entries[j].key_id == 3072)
      {
        header->set_crs((int)lasreader->header.vlr_geo_key_entries[j].value_offset);
        break;
      }
    }
  }

  if (lasreader->header.vlr_geo_ogc_wkt)
  {
    for (unsigned int j = 0; j < lasreader->header.number_of_variable_length_records; j++)
    {
      if (lasreader->header.vlrs[j].record_id == 2112)
      {
        char* data = (char*)lasreader->header.vlrs[j].data;
        int len = strnlen(data, lasreader->header.vlrs[j].record_length_after_header);
        std::string wkt(data, len);
        header->set_crs(wkt);
        break;
      }
    }
  }

  // The LAS 1.4 spec also allows the WKT projection record (user_id "LASF_Projection",
  // record_id 2112) to live in an Extended VLR. LASlib's vlr_geo_ogc_wkt flag and the
  // vlrs[] array only cover regular VLRs, so we have to iterate evlrs[] separately.
  #ifdef USING_GDAL
  if (!header->crs.is_valid())
  #endif
  {
    for (unsigned int j = 0; j < lasreader->header.number_of_extended_variable_length_records; j++)
    {
      const LASevlr& evlr = lasreader->header.evlrs[j];
      if (strncmp(evlr.user_id, "LASF_Projection", 16) == 0 && evlr.record_id == 2112 && evlr.data != nullptr)
      {
        char* data = (char*)evlr.data;
        size_t len = strnlen(data, (size_t)evlr.record_length_after_header);
        std::string wkt(data, len);
        header->set_crs(wkt);
        break;
      }
    }
  }

  header->spatial_index = (lasreader->get_index() != nullptr) || (lasreader->get_copcindex() != nullptr);


  // COPC info
  COPCindex* copc_index = lasreader->get_copcindex();
  if (copc_index)
  {
    if (lasreader->header.vlr_copc_info)
      header->copc_root_spacing = lasreader->header.vlr_copc_info->spacing;

    if (lasreader->header.vlr_copc_info && lasreader->header.vlr_copc_entries)
    {
      I32 max_octree_level = 0;
      for (U32 j = 0 ; j < lasreader->header.number_of_copc_entries ; j++)
      {
        if (lasreader->header.vlr_copc_entries[j].key.depth > max_octree_level)
          max_octree_level = lasreader->header.vlr_copc_entries[j].key.depth;
      }
      header->copc_points_per_level.resize(max_octree_level+1);
      header->copc_voxels_per_level.resize(max_octree_level+1);

      for (U32 j = 0 ; j < lasreader->header.number_of_copc_entries ; j++)
      {
        header->copc_points_per_level[lasreader->header.vlr_copc_entries[j].key.depth] += lasreader->header.vlr_copc_entries[j].point_count;
        header->copc_voxels_per_level[lasreader->header.vlr_copc_entries[j].key.depth]++;
      }
    }
  }

  // Copy VLRS
  header->vlrs.reserve(lasreader->header.number_of_variable_length_records);
  for (unsigned int i = 0; i < lasreader->header.number_of_variable_length_records; i++)
  {
    LASvlr& src = lasreader->header.vlrs[i];
    VLR vlr;

    vlr.reserved = src.reserved;
    memcpy(vlr.user_id, src.user_id, 16);
    vlr.record_id = src.record_id;
    vlr.record_length_after_header = src.record_length_after_header;
    memcpy(vlr.description, src.description, 32);

    if (src.record_length_after_header > 0)
    {
      vlr.data = new unsigned char[src.record_length_after_header];
      if (!vlr.data)
        throw std::runtime_error("VLR memory allocation failled");

      memcpy(vlr.data, src.data, src.record_length_after_header);
    }

    header->vlrs.emplace_back(vlr);
  }

  // Copy EVLRs. Skip the records that are rebuilt by the writer: the COPC EPT hierarchy
  // (copc/1000) and the projection records (LASF_Projection), already parsed into header->crs
  // above. Also skip records LASlib consumed without keeping their payload (e.g. 'laszip encoded'
  // or the 'LAStools' spatial index): data is null while the record length is not 0.
  header->evlrs.reserve(lasreader->header.number_of_extended_variable_length_records);
  for (unsigned int i = 0; i < lasreader->header.number_of_extended_variable_length_records; i++)
  {
    LASevlr& src = lasreader->header.evlrs[i];

    if (strncmp(src.user_id, "copc", 16) == 0 && src.record_id == 1000) continue;
    if (strncmp(src.user_id, "LASF_Projection", 16) == 0) continue;
    if (src.record_length_after_header > 0 && src.data == nullptr) continue;

    EVLR evlr;
    evlr.reserved = src.reserved;
    memcpy(evlr.user_id, src.user_id, 16);
    evlr.record_id = src.record_id;
    evlr.record_length_after_header = src.record_length_after_header;
    memcpy(evlr.description, src.description, 32);

    if (src.record_length_after_header > 0)
    {
      evlr.data = new unsigned char[src.record_length_after_header];
      memcpy(evlr.data, src.data, src.record_length_after_header);
    }

    header->evlrs.emplace_back(std::move(evlr));
  }

  if (read_first_point)
  {
    lasreader->read_point();
    header->gpstime = lasreader->point.get_gps_time();
    lasreader->seek(0);
  }
}

void LASio::init(const Header* header)
{
  if (lasheader != nullptr)
    throw std::logic_error("Internal error. LASheader is already initialized."); // # nocov

  if (lasreader)
    throw std::logic_error("Internal error. This interface has been created as a reader"); // # nocov

  int version_minor = 2;


  int pdf = header->point_data_format;
  if (pdf == 0xFF) // Autodetect
  {
    bool has_gps = header->schema.find_attribute("gpstime") != nullptr;
    bool has_rgb = header->schema.find_attribute("R") != nullptr;
    bool has_nir = header->schema.find_attribute("NIR") != nullptr;
    bool has_overlap = header->schema.find_attribute("Overlap") != nullptr;
    pdf = guess_point_data_format(has_gps, has_rgb, has_nir, has_overlap);
  }

  version_minor = header->version_minor;
  if (version_minor == 0xFF) // Autodetect
  {
    version_minor = (pdf >= 6 || !header->evlrs.empty()) ? 4 : 2;
  }

  if (!header->evlrs.empty() && version_minor < 4)
  {
    throw std::invalid_argument(
        "Invalid format: EVLRs are not compatible with version < 4. "
        "This error likely occurs because the version was enforced manually "
        "while the header contains extended variable length records."
    );
  }

  if ((pdf >= 6) && (version_minor < 4))
  {
    throw std::invalid_argument(
        "Invalid format: pdrf > 5 is not compatible with version < 4. "
        "This error likely occurs because the version was enforced manually, "
        "while the pdrf value was inferred from the point attributes and ended up being incompatible."
    );
  }

  if ((pdf >= 4) && (version_minor < 3))
  {
    throw std::invalid_argument(
        "Invalid format: pdrf > 3 is not compatible with version < 3. "
        "This error likely occurs because the version was enforced manually, "
        "while the pdrf value was inferred from the point attributes and ended up being incompatible."
    );
  }

  if ((pdf >= 2) && (version_minor < 2))
  {
    throw std::invalid_argument(
        "Invalid format: pdrf > 1 is not compatible with version < 2. "
        "This error likely occurs because the version was enforced manually, "
        "while the pdrf value was inferred from the point attributes and ended up being incompatible."
    );
  }

  lasheader = new LASheader();
  lasheader->file_source_ID       = 0;
  lasheader->version_major        = 1;
  lasheader->version_minor        = version_minor;
  lasheader->header_size          = get_header_size(version_minor);
  lasheader->offset_to_point_data = get_header_size(version_minor);
  lasheader->file_creation_year   = header->file_creation_year;
  lasheader->file_creation_day    = header->file_creation_day;
  lasheader->point_data_format    = pdf;
  lasheader->point_data_record_length = get_point_data_record_length(lasheader->point_data_format);
  lasheader->x_scale_factor       = header->schema.attributes[AttributeCore::X].scale_factor;
  lasheader->y_scale_factor       = header->schema.attributes[AttributeCore::Y].scale_factor;
  lasheader->z_scale_factor       = header->schema.attributes[AttributeCore::Z].scale_factor;
  lasheader->x_offset             = header->schema.attributes[AttributeCore::X].value_offset;
  lasheader->y_offset             = header->schema.attributes[AttributeCore::Y].value_offset;
  lasheader->z_offset             = header->schema.attributes[AttributeCore::Z].value_offset;
  lasheader->number_of_point_records = 0;
  copc_bbox[0] = header->min_x; copc_bbox[1] = header->min_y; copc_bbox[2] = header->min_z;
  copc_bbox[3] = header->max_x; copc_bbox[4] = header->max_y; copc_bbox[5] = header->max_z;
  copc_npoints = header->number_of_point_records;
  /*lasheader->min_x                = xmin;
  lasheader->min_y                = ymin;
  lasheader->max_x                = xmax;
  lasheader->max_y                = ymax;*/
  std::strncpy(lasheader->generating_software, "lasr with LASlib", 32);

  if (header->adjusted_standard_gps_time)
    lasheader->set_global_encoding_bit(0);

  // COPY VLRs
  for (const auto& vlr : header->vlrs)
  {
    unsigned char* data = new unsigned char[vlr.record_length_after_header];
    if (!data)
      throw std::runtime_error("VLR memory allocation failled");

    memcpy(data, vlr.data, vlr.record_length_after_header);

    // user_id and description are not necessarily null-terminated (16 and 32 chars per specs)
    char user_id[17] = {0};
    char description[33] = {0};
    memcpy(user_id, vlr.user_id, 16);
    memcpy(description, vlr.description, 32);
    lasheader->add_vlr(user_id, vlr.record_id, vlr.record_length_after_header, data, TRUE, description);
  }

  // COPY EVLRs (written by LASlib when closing the file)
  for (const auto& evlr : header->evlrs)
  {
    if (evlr.record_length_after_header > UINT32_MAX)
      throw std::invalid_argument("EVLR too large: LASlib cannot write EVLRs larger than 4 GB");

    unsigned char* data = nullptr;
    if (evlr.record_length_after_header > 0)
    {
      data = new unsigned char[evlr.record_length_after_header];
      memcpy(data, evlr.data, evlr.record_length_after_header);
    }

    char user_id[17] = {0};
    char description[33] = {0};
    memcpy(user_id, evlr.user_id, 16);
    memcpy(description, evlr.description, 32);
    lasheader->add_evlr(user_id, evlr.record_id, (I64)evlr.record_length_after_header, data, TRUE, description);
  }

  reset_accessor();

  extrabytes_offsets.clear();
  for (size_t i = 0 ; i < header->schema.attributes.size() ; i++)
  {
    const Attribute& attribute = header->schema.attributes[i];

    if (lascoreattributes.count(attribute.name) == 0)
    {
      LASattribute attr(attribute.type-1, attribute.name.c_str(), attribute.description.c_str());
      if (attribute.scale_factor != 1.0) attr.set_scale(attribute.scale_factor);
      if (attribute.value_offset != 0.0) attr.set_offset(attribute.value_offset);
      lasheader->add_attribute(attr);
      extrabytes_offsets.push_back(attribute.offset);
    }
  }

  lasheader->update_extra_bytes_vlr();
  lasheader->point_data_record_length += lasheader->get_attributes_size();

  if (!header->get_wkt().empty())
  {
    std::string wkt = header->get_wkt();
    lasheader->set_global_encoding_bit(4);
    lasheader->set_geo_ogc_wkt(wkt.size(), wkt.c_str(), false);
  }

  if (point) delete point;

  point = new LASpoint;
  point->init(lasheader, lasheader->point_data_format, lasheader->point_data_record_length, lasheader);

  reset_accessor();
}

void LASaccessors::to_point(const LASpoint& lp, const LASheader& h, Point* p)
{
  p->zero();
  p->set_X(lp.get_X());
  p->set_Y(lp.get_Y());
  p->set_Z(lp.get_Z());
  intensity(p, lp.get_intensity());
  returnnumber(p, lp.get_return_number());
  numberofreturns(p, lp.get_number_of_returns());
  classification(p, lp.get_classification());
  userdata(p, lp.get_user_data());
  psid(p, lp.get_point_source_ID());
  scanangle(p, lp.get_scan_angle());
  gpstime(p, lp.get_gps_time());
  scannerchannel(p, lp.get_extended_scanner_channel());
  red(p, lp.get_R());
  green(p, lp.get_G());
  blue(p, lp.get_B());
  nir(p, lp.get_NIR());
  // i indexes the header attributes, j the accessors of the attributes actually read (see populate_header) #320
  for (int i = 0, j = 0 ; i < h.number_attributes ; i++)
  {
    if (h.attributes[i].data_type == 0 || h.attributes[i].data_type > 10) continue; // Don't read raw bytes and deprecated types
    AttributeAccessor& accessor = extrabytes[j++];
    // #117: skip extra-byte attributes that the point record does not actually back
    // (malformed Extra Bytes VLR, see populate_header) to avoid a null/OOB dereference.
    if (lp.extra_bytes == nullptr ||
        h.attribute_starts[i] + h.attribute_sizes[i] > lp.extra_bytes_number)
      continue;
    accessor(p, lp.get_attribute_as_float(i));
  }
  eof_bit(p, lp.get_edge_of_flight_line());
  scandirection_bit(p, lp.get_scan_direction_flag());
  withheld_bit(p, lp.get_withheld_flag());
  synthetic_bit(p, lp.get_synthetic_flag());
  keypoint_bit(p, lp.get_keypoint_flag());
  overlap_bit(p, lp.get_extended_overlap_flag());
}

bool LASio::read_point(Point* p)
{
  if (!parallel_started) start_parallel(p->schema);

  // The points are decoded and converted by the threads
  if (blocks)
  {
    const unsigned char* record = blocks->next();
    if (record == nullptr) return false;
    std::memcpy(p->data, record, p->schema->total_point_size);
    return true;
  }

  if (!lasreader->read_point()) return false;
  to_point(lasreader->point, lasreader->header, p);
  return true;
}

// Starts the parallel decoding when it was requested (set_threads()) and is possible
void LASio::start_parallel(const AttributeSchema* schema)
{
  parallel_started = true;
  if (nthreads < 2) return;

  LASaccessors accessors = *this;
  auto convert = [accessors, schema](const LASpoint& lp, const LASheader& h, unsigned char* record) mutable
  {
    Point p(record, schema);
    accessors.to_point(lp, h, &p);
  };

  try
  {
    blocks.reset(new LazBlocks(*lasreadopener, *lasreader, nthreads, schema->total_point_size, convert));
    decoding = "with " + std::to_string(blocks->threads()) + " threads";
  }
  catch (const std::exception& e)
  {
    decoding = std::string("sequentially: ") + e.what();
  }
}

bool LASio::write_point(Point* p)
{
  point->set_x(p->get_x());
  point->set_y(p->get_y());
  point->set_z(p->get_z());
  point->set_intensity(intensity(p));
  point->set_return_number(returnnumber(p));
  point->set_number_of_returns(numberofreturns(p));
  point->set_user_data(userdata(p));
  point->set_point_source_ID(psid(p));
  point->set_classification(classification(p));
  point->set_scan_angle(scanangle(p));
  point->set_gps_time(gpstime(p));
  point->set_R(red(p));
  point->set_G(green(p));
  point->set_B(blue(p));
  point->set_NIR(nir(p));
  point->set_edge_of_flight_line(eof_bit(p));
  point->set_scan_direction_flag(scandirection_bit(p));
  point->set_synthetic_flag(synthetic_bit(p));
  point->set_withheld_flag(withheld_bit(p));
  point->set_keypoint_flag(keypoint_bit(p));

  point->set_extended_overlap_flag(overlap_bit(p));
  point->set_extended_scanner_channel(scannerchannel(p));
  point->set_extended_return_number(returnnumber(p));
  point->set_extended_number_of_returns(numberofreturns(p));

  for (size_t i = 0 ; i < extrabytes_offsets.size() ; i++)
    point->set_attribute(i, p->data + extrabytes_offsets[i]);

  laswriter->write_point(point);
  laswriter->update_inventory(point);

  return true;
}

void LASio::write_lax(const std::string& file, bool overwrite, bool embedded, IProgress* progress)
{
  // Initialize las objects
  const char* filechar = const_cast<char*>(file.c_str());
  LASreadOpener lasreadopener;
  lasreadopener.set_file_name(filechar);
  lasreadopener.set_decompress_selective(LASZIP_DECOMPRESS_SELECTIVE_CHANNEL_RETURNS_XY);
  LASreader* lasreader = lasreadopener.open();

  if (!lasreader)
    throw std::runtime_error("LASlib internal error"); // # nocov

  // This file is already copc indexed. Exit
  if (lasreader->get_copcindex())
  {
    return;
  }

  // This file is already indexed
  if (lasreader->get_index() && !overwrite)
  {
    lasreader->close();
    delete lasreader;
    return;
  }

  // setup the quadtree
  LASquadtree* lasquadtree = new LASquadtree;

  float w = lasreader->header.max_x - lasreader->header.min_x;
  float h = lasreader->header.max_y - lasreader->header.min_y;
  F32 t;

  if ((w < 1000) && (h < 1000))
    t = 10.0;
  else if ((w < 10000) && (h < 10000)) // # nocov start
    t = 100.0;
  else if ((w < 100000) && (h < 100000))
    t = 1000.0;
  else if ((w < 1000000) && (h < 1000000))
    t = 10000.0;
  else
    t = 100000.0; // # nocov end

  lasquadtree->setup(lasreader->header.min_x, lasreader->header.max_x, lasreader->header.min_y, lasreader->header.max_y, t);

  uint64_t n = std::max(static_cast<U64>(lasreader->header.number_of_point_records), lasreader->header.extended_number_of_point_records);

  LASindex lasindex;
  lasindex.prepare(lasquadtree, 1000);

  if (progress)
  {
    progress->reset();
    progress->set_total(n);
  }

  while (lasreader->read_point())
  {
    lasindex.add(lasreader->point.get_x(), lasreader->point.get_y(), (U32)(lasreader->p_cnt-1));

    if (progress)
    {
      (*progress)++;
      progress->show();
    }
  }

  lasreader->close();
  delete lasreader;

  int minimum_points = 100000;
  int maximum_intervals = -20;
  lasindex.complete(minimum_points, maximum_intervals);

  if (embedded)
  {
    if ( !lasindex.append(lasreadopener.get_file_name()))
    {
      lasindex.write(lasreadopener.get_file_name());
    }
  }
  else
  {
    lasindex.write(lasreadopener.get_file_name());
  }

  if (progress) progress->done();
}

bool LASio::is_opened()
{
  return (lasreader != nullptr || laswriter != nullptr);
}

bool LASio::seek(int64_t index)
{
  if (lasreader == nullptr || index < 0) return false;

  // A seek reads sequentially from there: the parallel decoder (if any) is stopped. It never moved
  // the main reader, which is still at the start.
  blocks.reset();
  parallel_started = true;

  // A COPC reader walks its spatial index and only honours a seek once it has started: its first read jumps to the
  // first node. So a reader that has not read yet reads one point before seeking.
  if (lasreader->p_cnt == 0) lasreader->read_point();

  return lasreader->seek(index);
}

std::vector<uint64_t> LASio::chunk_starts()
{
  std::vector<uint64_t> starts;
  if (lasreader == nullptr) return starts;

  const LASzip* laszip = lasreader->header.laszip;
  if (laszip == nullptr || laszip->compressor < LASZIP_COMPRESSOR_POINTWISE_CHUNKED) return starts;

  const uint64_t total = lasreader->npoints;

  // Fixed size: the chunks are implied by the size.
  if (laszip->chunk_size != U32_MAX)
  {
    if (laszip->chunk_size == 0) return starts;
    for (uint64_t p = 0 ; p < total ; p += laszip->chunk_size) starts.push_back(p);
    starts.push_back(total);
    return starts;
  }

  // Variable size (adaptive chunking): laslib keeps the chunk table private. The only variable chunking in practice
  // is COPC, where each node of the hierarchy is exactly one chunk and the hierarchy gives its number of points.
  // Chunks follow each other in the file, so sorting the nodes by offset gives the chunks in order.
  if (lasreader->header.vlr_copc_entries == nullptr) return starts;

  std::vector<const LASvlr_copc_entry*> nodes;
  for (U32 i = 0 ; i < lasreader->header.number_of_copc_entries ; i++)
  {
    const LASvlr_copc_entry* entry = &lasreader->header.vlr_copc_entries[i];
    if (entry->point_count > 0) nodes.push_back(entry); // < 0: pointer to another page of the hierarchy
  }
  std::sort(nodes.begin(), nodes.end(), [](const LASvlr_copc_entry* a, const LASvlr_copc_entry* b) { return a->offset < b->offset; });

  uint64_t sum = 0;
  for (const LASvlr_copc_entry* node : nodes)
  {
    starts.push_back(sum);
    sum += node->point_count;
  }
  starts.push_back(sum);

  if (sum != total) starts.clear(); // not the chunks of this file: no parallel reading
  return starts;
}

int64_t LASio::p_count()
{
  return lasreader->p_cnt;
}

void LASio::close()
{
  blocks.reset(); // joins the threads, which use the reader

  // LASlib throws its errors (see byebye()). Everything is released anyway. An error while closing a
  // reader is dropped: the error that matters was thrown while reading. An error while closing a writer
  // means the file is not written properly: it is thrown once everything is released.
  std::string writer_error;

  if (lasreader)
  {
    try { lasreader->close(); } catch (...) {}
    delete lasreader;
    lasreader = nullptr;
    lasheader = nullptr;
  }

  if (laswriter)
  {
    try
    {
      laswriter->update_header(lasheader, true);
      laswriter->close();
    }
    catch (const std::exception& e)
    {
      writer_error = e.what();
    }
    delete laswriter;
    laswriter = nullptr;

    delete lasheader;
    lasheader = nullptr;
  }

  if (lasreadopener)
  {
    delete lasreadopener;
    lasreadopener = nullptr;
  }

  if (laswriteopener)
  {
    delete laswriteopener;
    laswriteopener = nullptr;
  }

  if (point)
  {
    delete point;
    point = nullptr;
  }

  if (!writer_error.empty())
    throw std::runtime_error(writer_error);
}

void LASio::reset_accessor()
{
  intensity.reset();
  returnnumber.reset();
  numberofreturns.reset();
  userdata.reset();
  classification.reset();
  psid.reset();
  scanangle.reset();
  gpstime.reset();
  scannerchannel.reset();
  red.reset();
  green.reset();
  blue.reset();
  nir.reset();
  eof_bit.reset();
  scandirection_bit.reset();
  withheld_bit.reset();
  synthetic_bit.reset();
  keypoint_bit.reset();
  overlap_bit.reset();
  for (auto& accessor : extrabytes)
    accessor.reset();
}


int LASio::guess_point_data_format(bool has_gps, bool has_rgb, bool has_nir, bool has_overlap)
{
  if (has_nir) return 8; // NIR requires format 8 or 10 (fwf), choose 8

  // Start with all possible formats
  std::vector<int> formats = {0, 1, 2, 3, 6, 7, 8};

  // Filter formats based on conditions
  formats.erase(std::remove_if(formats.begin(), formats.end(), [&](int format)
  {
    if (has_overlap && (format < 6)) return true;                            // Overlap requires 6, 7, 8
    if (has_gps && (format == 0 || format == 2)) return true;                // GPS excludes 0 and 2
    if (has_rgb && (format == 0 || format == 1 || format == 6)) return true; // RGB excludes 0, 1, 6
    return false;
  }), formats.end());

  // Return the first remaining format (or handle error if none remain)
  return formats.empty() ? 0 : formats[0];
}

int LASio::get_header_size(int minor_version)
{
  int header_size = 0;

  switch (minor_version)
  {
  case 0:
  case 1:
  case 2:
    header_size = 227;
    break;
  case 3:
    header_size = 235;
    break;
  case 4:
    header_size = 375;
    break;
  default:
    header_size = -1;
  break;
  }

  return header_size;
}

int LASio::get_point_data_record_length(int point_data_format, int num_extrabytes)
{
  switch (point_data_format)
  {
  case 0: return 20 + num_extrabytes; break;
  case 1: return 28 + num_extrabytes; break;
  case 2: return 26 + num_extrabytes; break;
  case 3: return 34 + num_extrabytes; break;
  case 4: return 57 + num_extrabytes; break;
  case 5: return 63 + num_extrabytes; break;
  case 6: return 30 + num_extrabytes; break;
  case 7: return 36 + num_extrabytes; break;
  case 8: return 38 + num_extrabytes; break;
  case 9: return 59 + num_extrabytes; break;
  case 10: return 67 + num_extrabytes; break;
  default: return 0; break;
  }
}

void LASio::set_copc_max_depth(int depth)
{
  copc_depth = depth;
}
void LASio::set_copc_density(int density)
{
  copc_density = density;
}
