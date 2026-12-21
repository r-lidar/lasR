#ifndef COPCWRITER_H
#define COPCWRITER_H

#include "laswriter_copc.hpp"
#include "lascopc.hpp"

#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

// Experimental COPC writer. Unlike LASwriterCOPC, the points are not all stored before writing. Each
// point is inserted in the octree when it is received. At each depth, it takes a free cell of the
// occupancy grid of its octant or the cell of a point with a larger hash (that point goes deeper).
// The octants of depth <= 2 stay in memory. When the memory used by the other ones exceeds the
// budget, the heaviest are closed (their points are final, the next points go deeper) and the
// largest buffers are written in a temporary file. The octree is built on the expected bounding
// box and rebuilt larger if a point is outside.
class COPCwriter : public LASwriterCOPC
{
public:
  COPCwriter(F64 min_x, F64 min_y, F64 min_z, F64 max_x, F64 max_y, F64 max_z, U64 number_of_points);
  ~COPCwriter();
  BOOL open(const char* file_name, const LASheader* header);
  BOOL write_point(const LASpoint* point) override;
  I64 close(BOOL update_npoints=TRUE) override;

private:
  struct Octant
  {
    std::unordered_map<I32, U32> occupancy;   // cell -> index of the point in residents
    std::vector<U64> hashes;                  // hashes of the residents
    std::vector<U8> residents;                // points that can still be replaced
    std::vector<U8> buffer;                   // final points
    std::vector<std::pair<U64, U64>> extents; // final points in the temporary file (offset, size)
    bool closed = false;                      // takes no more points
    U64 size() const { U64 n = residents.size() + buffer.size(); for (const auto& e : extents) n += e.second; return n; }
  };

  void build_octree();
  void grow_octree(const LASpoint* p);
  bool inside(const LASpoint* p) const;
  void insert(U8* data);
  void reduce_memory();
  void flush(Octant& octant);
  void spill(Octant& octant);
  void read(const Octant& octant, std::fstream& f, std::vector<U8>& points);
  void remove_tmp();
  std::vector<EPTkey> sorted_keys() const;

private:
  EPToctree* octree;
  I32 depth;
  F64 bbox[6];
  U64 expected_points;
  std::vector<U8> record;
  std::string error;
  std::unordered_map<EPTkey, Octant, EPTKeyHasher> registry;

  // Memory used by the points that can be released
  U64 resident_bytes;
  U64 buffer_bytes;
  U64 budget;

  // Temporary file
  std::string file_name;
  std::string tmp_name;
  std::fstream tmp;
  U64 tmp_size;
  I32 ntmp;
};

#endif
