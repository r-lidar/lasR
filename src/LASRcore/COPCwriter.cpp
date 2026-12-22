#include "COPCwriter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <tuple>

// Memory used by a resident point in addition to its bytes (hash, occupancy)
static const U64 RESIDENT_OVERHEAD = 64;

// FNV-1a. A pseudo random order of the points that only depends on the points.
static U64 hash_point(const U8* data, U32 size)
{
  U64 h = 14695981039346656037ULL;
  for (U32 i = 0 ; i < size ; i++) { h ^= data[i]; h *= 1099511628211ULL; }
  return h;
}

// Order of the points in a chunk: gps time, scanner channel and return number as LASwriterCOPC,
// then bytes so the order does not depend on the order of insertion
static bool point_order(const U8* a, const U8* b, U32 size)
{
  F64 ta, tb;
  memcpy(&ta, a + 22, 8);
  memcpy(&tb, b + 22, 8);
  bool na = std::isnan(ta);
  bool nb = std::isnan(tb);
  if (na != nb) return nb;
  if (!na && ta != tb) return ta < tb;
  if ((a[15] & 0x30) != (b[15] & 0x30)) return (a[15] & 0x30) < (b[15] & 0x30);
  if ((a[14] & 0x0F) != (b[14] & 0x0F)) return (a[14] & 0x0F) < (b[14] & 0x0F);
  return memcmp(a, b, size) < 0;
}

COPCwriter::COPCwriter()
{
  memory = 0;
  budget = 512ULL*1024*1024;
  const char* env = std::getenv("LASR_COPC_MEMORY_BUDGET");
  F64 b = env ? std::atof(env) : 0;
  if (b >= 1) budget = (U64)b;
}

COPCwriter::~COPCwriter()
{
  if (!tmp.is_open()) return;
  tmp.close();
  std::remove(tmp_name.c_str());
}

BOOL COPCwriter::open(const char* file_name, const LASheader* header)
{
  if (!LASwriterCOPC::open(file_name, header, 2)) return FALSE;
  record.resize(point->total_point_size);

  tmp_name = std::string(file_name) + ".lasr_tmp";
  tmp.open(tmp_name, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
  if (!tmp.is_open()) LASwriterLAS::close();
  return tmp.is_open();
}

BOOL COPCwriter::write_point(const LASpoint* point)
{
  if (gpstime_maximum < point->get_gps_time()) gpstime_maximum = point->get_gps_time();
  if (gpstime_minimum > point->get_gps_time()) gpstime_minimum = point->get_gps_time();

  *this->point = *point; // format conversion
  this->point->copy_to(record.data());
  tmp.write((const char*)record.data(), record.size());
  return tmp.good(); // an error is thrown when closing the writer
}

// Search a place to insert the point stored in record
void COPCwriter::insert(const EPToctree& octree)
{
  U8* data = record.data();
  U32 size = record.size();
  U64 hash = hash_point(data, size);
  point->copy_from(data);

  for (I32 lvl = 0 ; lvl < copc_depth ; lvl++)
  {
    EPTkey key = octree.get_key(point, lvl);
    Octant& octant = registry[key];
    if (octant.closed) continue;

    I32 cell = octree.get_cell(point, key);
    auto it = octant.occupancy.find(cell);
    if (it == octant.occupancy.end())
    {
      octant.occupancy.emplace(cell, (U32)octant.hashes.size());
      octant.hashes.push_back(hash);
      octant.points.insert(octant.points.end(), data, data + size);
      if (lvl > 2) memory += size + RESIDENT_OVERHEAD;
      return;
    }

    // The point with the smaller hash keeps the cell, the other one goes deeper
    U64& other = octant.hashes[it->second];
    if (hash < other)
    {
      std::swap_ranges(data, data + size, octant.points.data() + (size_t)it->second * size);
      std::swap(hash, other);
      point->copy_from(data);
    }
  }

  // Last level: no occupancy grid, the point is inserted anyway
  std::vector<U8>& points = registry[octree.get_key(point, copc_depth)].points;
  points.insert(points.end(), data, data + size);
  memory += size;
}

// Write the last level then the heaviest octants in the temporary file until half of the budget is
// free. These octants are closed. The octants of depth <= 2 are never closed so the coarse levels
// sample all the points: they are not counted in the budget.
void COPCwriter::reduce_memory()
{
  std::vector<std::pair<U64, EPTkey>> octants;
  for (const auto& it : registry)
  {
    if (it.second.points.empty()) continue;
    if (it.first.d == copc_depth) octants.push_back({UINT64_MAX, it.first});
    else if (it.first.d > 2) octants.push_back({it.second.hashes.size(), it.first});
  }
  std::sort(octants.rbegin(), octants.rend());

  std::streampos position = tmp.tellg();
  tmp.seekp(0, std::ios::end);
  for (const auto& it : octants)
  {
    if (it.first != UINT64_MAX && memory <= budget/2) break;
    Octant& octant = registry[it.second];
    memory -= octant.points.size() + octant.hashes.size()*RESIDENT_OVERHEAD;
    octant.extents.push_back({(U64)tmp.tellp(), octant.points.size()});
    tmp.write((const char*)octant.points.data(), octant.points.size());
    octant = Octant{{}, {}, {}, std::move(octant.extents), true};
  }
  if (!tmp.seekg(position)) throw std::runtime_error("cannot write in the temporary file " + tmp_name);
}

I64 COPCwriter::close(BOOL update_npoints)
{
  U32 size = record.size();
  std::vector<LASvlr_copc_entry> entries;

  // The bounding box and the number of points are now known
  inventory.update_header(header);
  EPToctree octree(*header);
  octree.set_gridsize(copc_density);
  if (copc_depth < 0) copc_depth = EPToctree::compute_max_depth(*header, max_points_per_octant);
  if (copc_depth > 10) copc_depth = 10;

  try
  {
    // Insert the points in the octree
    if (!tmp.seekg(0)) throw std::runtime_error("cannot write in the temporary file " + tmp_name);
    for (U64 i = 0 ; i < header->extended_number_of_point_records ; i++)
    {
      if (!tmp.read((char*)record.data(), size)) throw std::runtime_error("cannot read the temporary file " + tmp_name);
      insert(octree);
      if (memory > budget) reduce_memory();
    }

    // Depth first: the parents are before their children
    std::vector<EPTkey> keys;
    for (const auto& it : registry) keys.push_back(it.first);
    std::sort(keys.begin(), keys.end(), [](const EPTkey& a, const EPTkey& b) { return std::tie(a.d, a.x, a.y, a.z) < std::tie(b.d, b.x, b.y, b.z); });

    // Too small octants are moved in their parent (deepest first)
    for (auto key = keys.rbegin() ; key != keys.rend() ; key++)
    {
      Octant& octant = registry[*key];
      if (key->d == 0 || octant.size() > (U64)min_points_per_octant*size) continue;

      Octant& parent = registry[key->get_parent()];
      parent.points.insert(parent.points.end(), octant.points.begin(), octant.points.end());
      parent.extents.insert(parent.extents.end(), octant.extents.begin(), octant.extents.end());

      // The octant must be in the hierarchy because it may have children
      if (key->d < copc_depth) entries.push_back({{key->d, key->x, key->y, key->z}, 0, 0, 0});
      registry.erase(*key);
    }

    // Write one chunk per octant
    std::vector<U8*> order;
    for (const EPTkey& key : keys)
    {
      auto it = registry.find(key);
      if (it == registry.end()) continue;

      // All the points of the octant
      std::vector<U8> points = std::move(it->second.points);
      for (const auto& extent : it->second.extents)
      {
        size_t n = points.size();
        points.resize(n + extent.second);
        tmp.seekg((std::streamoff)extent.first);
        if (!tmp.read((char*)points.data() + n, extent.second)) throw std::runtime_error("cannot read the temporary file " + tmp_name);
      }
      registry.erase(it);

      // The points *MUST* be sorted (to optimize compression)
      order.resize(points.size()/size);
      for (size_t i = 0 ; i < order.size() ; i++) order[i] = points.data() + i*size;
      std::sort(order.begin(), order.end(), [size](const U8* a, const U8* b) { return point_order(a, b, size); });

      I64 offset = LASwriterLAS::tell();
      for (U8* p : order)
      {
        point->copy_from(p);
        LASwriterLAS::write_point(point);
      }
      LASwriterLAS::chunk();
      entries.push_back({{key.d, key.x, key.y, key.z}, (U64)offset, (U32)(LASwriterLAS::tell() - offset), (I32)order.size()});
    }
  }
  catch (...)
  {
    // The file is closed before the error is thrown (see LASio::close())
    LASwriterLAS::close(update_npoints);
    throw;
  }

  // Update the COPC VLR info
  LASvlr_copc_info* info = (LASvlr_copc_info*)header->vlrs[0].data;
  info->center_x = octree.get_center_x();
  info->center_y = octree.get_center_y();
  info->center_z = octree.get_center_z();
  info->gpstime_maximum = gpstime_maximum;
  info->gpstime_minimum = gpstime_minimum;
  info->halfsize = octree.get_halfsize();
  info->spacing = (octree.get_halfsize() * 2) / octree.get_gridsize();

  // Construct the EPT hierarchy eVLR
  LASvlr_copc_entry* hierarchy = new LASvlr_copc_entry[entries.size()];
  std::copy(entries.begin(), entries.end(), hierarchy);
  header->evlrs[0].record_length_after_header = entries.size()*sizeof(LASvlr_copc_entry);
  header->evlrs[0].data = (U8*)hierarchy;

  LASwriterLAS::update_header(header, TRUE, TRUE);
  return LASwriterLAS::close(update_npoints);
}
