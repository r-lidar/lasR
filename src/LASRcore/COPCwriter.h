#ifndef COPCWRITER_H
#define COPCWRITER_H

#include "laswriter_copc.hpp"
#include "lascopc.hpp"

#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

// Experimental COPC writer. Same as LASwriterCOPC but the points are stored in a temporary file
// instead of the memory. The octree is built when closing. At each depth, a point takes a free cell
// of the occupancy grid of its octant or the cell of a point with a larger hash (that point goes
// deeper). The octants of depth <= 2 stay in memory. When the memory used by the other ones exceeds
// the budget, the heaviest are closed (their points are final, the next points go deeper) and the
// final points are written at the end of the temporary file.
class COPCwriter : public LASwriterCOPC
{
public:
  COPCwriter();
  ~COPCwriter();
  BOOL open(const char* file_name, const LASheader* header);
  BOOL write_point(const LASpoint* point) override;
  I64 close(BOOL update_npoints=TRUE) override;

private:
  struct Octant
  {
    std::unordered_map<I32, U32> occupancy;   // cell -> index of the point
    std::vector<U64> hashes;                  // hashes of the points (none at the last level)
    std::vector<U8> points;
    std::vector<std::pair<U64, U64>> extents; // final points in the temporary file (offset, size)
    bool closed = false;                      // takes no more points
    U64 size() const { U64 n = points.size(); for (const auto& e : extents) n += e.second; return n; }
  };

  void insert(const EPToctree& octree);
  void reduce_memory();

private:
  std::vector<U8> record;
  std::unordered_map<EPTkey, Octant, EPTKeyHasher> registry;

  U64 memory; // used by the points that can be released
  U64 budget;

  std::string tmp_name;
  std::fstream tmp;
};

#endif
