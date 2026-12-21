#include "COPCwriter.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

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

static bool depth_first(const EPTkey& a, const EPTkey& b)
{
  if (a.d != b.d) return a.d < b.d;
  if (a.x != b.x) return a.x < b.x;
  if (a.y != b.y) return a.y < b.y;
  return a.z < b.z;
}

COPCwriter::COPCwriter(F64 min_x, F64 min_y, F64 min_z, F64 max_x, F64 max_y, F64 max_z, U64 number_of_points)
{
  octree = 0;
  depth = -1;
  bbox[0] = min_x; bbox[1] = min_y; bbox[2] = min_z;
  bbox[3] = max_x; bbox[4] = max_y; bbox[5] = max_z;
  expected_points = number_of_points;

  resident_bytes = 0;
  buffer_bytes = 0;
  budget = 512ULL*1024*1024;
  const char* env = std::getenv("LASR_COPC_MEMORY_BUDGET");
  F64 b = env ? std::atof(env) : 0;
  if (b >= 1) budget = (U64)b;

  tmp_size = 0;
  ntmp = 0;
}

COPCwriter::~COPCwriter()
{
  remove_tmp();
  delete octree;
}

BOOL COPCwriter::open(const char* file_name, const LASheader* header)
{
  this->file_name = file_name;
  if (!LASwriterCOPC::open(file_name, header, 2)) return FALSE;
  record.resize(point->total_point_size);
  return TRUE;
}

BOOL COPCwriter::write_point(const LASpoint* point)
{
  // An error is thrown when closing the writer (see LASio::close())
  if (!error.empty()) return FALSE;

  try
  {
    if (octree == 0) build_octree();

    if (gpstime_maximum < point->get_gps_time()) gpstime_maximum = point->get_gps_time();
    if (gpstime_minimum > point->get_gps_time()) gpstime_minimum = point->get_gps_time();

    *this->point = *point; // format conversion
    this->point->copy_to(record.data());
    if (!inside(this->point)) grow_octree(this->point);

    insert(record.data());

    if (resident_bytes + buffer_bytes > budget) reduce_memory();
  }
  catch (const std::exception& e)
  {
    error = e.what();
    return FALSE;
  }

  return TRUE;
}

// Build the octree on the bounding box
void COPCwriter::build_octree()
{
  LASheader h;
  h.min_x = bbox[0]; h.min_y = bbox[1]; h.min_z = bbox[2];
  h.max_x = bbox[3]; h.max_y = bbox[4]; h.max_z = bbox[5];
  h.extended_number_of_point_records = expected_points;

  delete octree;
  octree = new EPToctree(h);
  octree->set_gridsize(copc_density);

  if (depth < 0)
  {
    depth = (copc_depth < 0) ? EPToctree::compute_max_depth(h, max_points_per_octant) : copc_depth;
    depth = (depth > 10) ? 10 : depth;
  }
}

// Within the resolution of the coordinates
bool COPCwriter::inside(const LASpoint* p) const
{
  F64 x = p->get_x();
  F64 y = p->get_y();
  F64 z = p->get_z();
  return octree->get_size() > 0 &&
         x >= octree->get_xmin() - header->x_scale_factor && x <= octree->get_xmax() + header->x_scale_factor &&
         y >= octree->get_ymin() - header->y_scale_factor && y <= octree->get_ymax() + header->y_scale_factor &&
         z >= octree->get_zmin() - header->z_scale_factor && z <= octree->get_zmax() + header->z_scale_factor;
}

// The point is outside the octree: the octree is rebuilt on a larger box and the points are inserted again
void COPCwriter::grow_octree(const LASpoint* p)
{
  F64 x[3]  = {p->get_x(), p->get_y(), p->get_z()};
  F64 lo[3] = {octree->get_xmin(), octree->get_ymin(), octree->get_zmin()};
  F64 hi[3] = {octree->get_xmax(), octree->get_ymax(), octree->get_zmax()};
  F64 scale[3] = {header->x_scale_factor, header->y_scale_factor, header->z_scale_factor};
  F64 size = 0;

  for (int i = 0 ; i < 3 ; i++)
  {
    bool outside = octree->get_size() <= 0 || x[i] < lo[i] || x[i] > hi[i];

    if (registry.empty())
    {
      // Nothing written yet: the expected box is wrong, it is moved on the point
      if (!outside) continue;
      F64 e = std::max(bbox[i+3] - bbox[i], 1000*scale[i]);
      bbox[i] = x[i] - e;
      bbox[i+3] = x[i] + e;
    }
    else
    {
      // The box contains the octree and the point...
      bbox[i] = std::min(lo[i], x[i]);
      bbox[i+3] = std::max(hi[i], x[i]);
      size = std::max(size, bbox[i+3] - bbox[i]);
    }
  }

  // ...and at least doubles toward the point
  for (int i = 0 ; i < 3 ; i++)
  {
    if (x[i] < lo[i]) bbox[i] -= size;
    if (x[i] > hi[i]) bbox[i+3] += size;
  }

  // Take the points out of the octree
  std::vector<EPTkey> keys = sorted_keys();
  std::unordered_map<EPTkey, Octant, EPTKeyHasher> old;
  old.swap(registry);
  std::fstream old_tmp;
  old_tmp.swap(tmp);
  std::string old_name = tmp_name;
  tmp_name.clear();
  tmp_size = 0;
  resident_bytes = 0;
  buffer_bytes = 0;

  build_octree();

  // Insert them again
  U32 point_size = point->total_point_size;
  std::vector<U8> points;
  for (const EPTkey& key : keys)
  {
    read(old[key], old_tmp, points);
    old.erase(key);
    for (size_t i = 0 ; i < points.size() ; i += point_size)
    {
      insert(&points[i]);
      if (resident_bytes + buffer_bytes > budget) reduce_memory();
    }
  }

  old_tmp.close();
  if (!old_name.empty()) std::remove(old_name.c_str());
}

// Search a place to insert the point
void COPCwriter::insert(U8* data)
{
  U32 size = point->total_point_size;
  U64 hash = hash_point(data, size);
  point->copy_from(data);

  for (I32 lvl = 0 ; lvl < depth ; lvl++)
  {
    EPTkey key = octree->get_key(point, lvl);
    Octant& octant = registry[key];
    if (octant.closed) continue;

    I32 cell = octree->get_cell(point, key);
    auto it = octant.occupancy.find(cell);
    if (it == octant.occupancy.end())
    {
      octant.occupancy.emplace(cell, (U32)octant.hashes.size());
      octant.hashes.push_back(hash);
      octant.residents.insert(octant.residents.end(), data, data + size);
      if (lvl > 2) resident_bytes += size + RESIDENT_OVERHEAD;
      return;
    }

    // The point with the smaller hash keeps the cell, the other one goes deeper
    U64& other = octant.hashes[it->second];
    if (hash < other)
    {
      std::swap_ranges(data, data + size, octant.residents.data() + (size_t)it->second * size);
      std::swap(hash, other);
      point->copy_from(data);
    }
  }

  // Last level: no occupancy grid, the point is inserted anyway
  Octant& octant = registry[octree->get_key(point, depth)];
  octant.buffer.insert(octant.buffer.end(), data, data + size);
  buffer_bytes += size;
}

// Close the heaviest octants deeper than 2 then write the largest buffers in the temporary file
// until half of the budget is free. The octants of depth <= 2 are never closed so the coarse levels
// sample all the points: they are not counted in the budget.
void COPCwriter::reduce_memory()
{
  typedef std::pair<U64, EPTkey> Weight;
  auto heaviest = [](const Weight& a, const Weight& b) { return a.first > b.first || (a.first == b.first && depth_first(a.second, b.second)); };
  std::vector<Weight> octants;

  for (const auto& it : registry)
  {
    if (it.first.d > 2 && !it.second.hashes.empty())
      octants.push_back({it.second.hashes.size(), it.first});
  }
  std::sort(octants.begin(), octants.end(), heaviest);
  for (size_t i = 0 ; i < octants.size() && resident_bytes > budget/2 ; i++)
    flush(registry[octants[i].second]);

  octants.clear();
  for (const auto& it : registry)
  {
    if (!it.second.buffer.empty())
      octants.push_back({it.second.buffer.size(), it.first});
  }
  std::sort(octants.begin(), octants.end(), heaviest);
  for (size_t i = 0 ; i < octants.size() && resident_bytes + buffer_bytes > budget/2 ; i++)
    spill(registry[octants[i].second]);
}

// The octant is closed: its points are final and the next points go deeper
void COPCwriter::flush(Octant& octant)
{
  resident_bytes -= octant.hashes.size() * (point->total_point_size + RESIDENT_OVERHEAD);
  buffer_bytes += octant.residents.size();
  octant.buffer.swap(octant.residents);
  std::vector<U64>().swap(octant.hashes);
  std::unordered_map<I32, U32>().swap(octant.occupancy);
  octant.closed = true;
}

// Write the final points of the octant in the temporary file
void COPCwriter::spill(Octant& octant)
{
  if (!tmp.is_open())
  {
    tmp_name = file_name + ".tmp" + std::to_string(ntmp++);
    tmp.open(tmp_name, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!tmp.is_open()) throw std::runtime_error("cannot create the temporary file " + tmp_name);
  }

  tmp.seekp((std::streamoff)tmp_size);
  tmp.write((const char*)octant.buffer.data(), (std::streamsize)octant.buffer.size());
  if (!tmp) throw std::runtime_error("cannot write in the temporary file " + tmp_name);

  octant.extents.push_back({tmp_size, octant.buffer.size()});
  tmp_size += octant.buffer.size();
  buffer_bytes -= octant.buffer.size();
  std::vector<U8>().swap(octant.buffer);
}

// All the points of the octant
void COPCwriter::read(const Octant& octant, std::fstream& f, std::vector<U8>& points)
{
  points.assign(octant.residents.begin(), octant.residents.end());
  points.insert(points.end(), octant.buffer.begin(), octant.buffer.end());
  for (const auto& extent : octant.extents)
  {
    size_t n = points.size();
    points.resize(n + extent.second);
    f.seekg((std::streamoff)extent.first);
    f.read((char*)points.data() + n, (std::streamsize)extent.second);
    if (!f) throw std::runtime_error("cannot read the temporary file of " + file_name);
  }
}

void COPCwriter::remove_tmp()
{
  if (tmp.is_open()) tmp.close();
  if (!tmp_name.empty()) std::remove(tmp_name.c_str());
  tmp_name.clear();
}

std::vector<EPTkey> COPCwriter::sorted_keys() const
{
  std::vector<EPTkey> keys;
  keys.reserve(registry.size());
  for (const auto& it : registry) keys.push_back(it.first);
  std::sort(keys.begin(), keys.end(), depth_first);
  return keys;
}

I64 COPCwriter::close(BOOL update_npoints)
{
  U32 size = point->total_point_size;
  std::vector<LASvlr_copc_entry> entries;

  auto entry = [](const EPTkey& key, U64 offset, I32 byte_size, I32 point_count)
  {
    LASvlr_copc_entry e;
    e.key.depth = key.d;
    e.key.x = key.x;
    e.key.y = key.y;
    e.key.z = key.z;
    e.offset = offset;
    e.byte_size = byte_size;
    e.point_count = point_count;
    return e;
  };

  try
  {
    if (!error.empty()) throw std::runtime_error(error);
    if (octree == 0) build_octree();

    std::vector<EPTkey> keys = sorted_keys();

    // Too small octants are moved in their nearest ancestor (deepest first)
    for (auto key = keys.rbegin() ; key != keys.rend() ; key++)
    {
      Octant& octant = registry[*key];
      if (key->d == 0 || octant.size() > (U64)min_points_per_octant*size) continue;

      EPTkey k = key->get_parent();
      while (k.d > 0 && registry.count(k) == 0) k = k.get_parent();
      Octant& parent = registry[k];
      parent.buffer.insert(parent.buffer.end(), octant.residents.begin(), octant.residents.end());
      parent.buffer.insert(parent.buffer.end(), octant.buffer.begin(), octant.buffer.end());
      parent.extents.insert(parent.extents.end(), octant.extents.begin(), octant.extents.end());

      // The octant must be in the hierarchy because it may have children
      if (key->d < depth) entries.push_back(entry(*key, 0, 0, 0));
      registry.erase(*key);
    }

    // Write one chunk per octant
    std::vector<U8> points;
    std::vector<U8*> order;
    for (const EPTkey& key : keys)
    {
      auto it = registry.find(key);
      if (it == registry.end()) continue;
      read(it->second, tmp, points);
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
      entries.push_back(entry(key, offset, (I32)(LASwriterLAS::tell() - offset), (I32)order.size()));
    }
  }
  catch (...)
  {
    // The file is closed before the error is thrown (see LASio::close())
    LASwriterLAS::close(update_npoints);
    throw;
  }

  remove_tmp();

  // Update the COPC VLR info
  LASvlr_copc_info* info = (LASvlr_copc_info*)header->vlrs[0].data;
  info->center_x = octree->get_center_x();
  info->center_y = octree->get_center_y();
  info->center_z = octree->get_center_z();
  info->gpstime_maximum = gpstime_maximum;
  info->gpstime_minimum = gpstime_minimum;
  info->halfsize = octree->get_halfsize();
  info->spacing = (octree->get_halfsize() * 2) / octree->get_gridsize();

  // Construct the EPT hierarchy eVLR
  LASvlr_copc_entry* hierarchy = new LASvlr_copc_entry[entries.size()];
  std::copy(entries.begin(), entries.end(), hierarchy);
  header->evlrs[0].record_length_after_header = entries.size()*sizeof(LASvlr_copc_entry);
  header->evlrs[0].data = (U8*)hierarchy;

  LASwriterLAS::update_header(header, TRUE, TRUE);
  return LASwriterLAS::close(update_npoints);
}
