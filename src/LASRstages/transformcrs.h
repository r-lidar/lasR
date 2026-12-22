#ifndef LASRTRANSFORMCRS_H
#define LASRTRANSFORMCRS_H

#include "Stage.h"

#include <cmath>
#include <map>
#include <memory>
#include <vector>

class LASRtransformcrs : public Stage
{
public:
  LASRtransformcrs() = default;
  bool process(PointCloud*& las) override;
  bool set_parameters(const nlohmann::json&) override;
  void set_crs(const CRS& crs) override;
  bool set_chunk(Chunk& chunk) override;
  void get_extent(double& xmin, double& ymin, double& xmax, double& ymax) override;
  std::string get_name() const override { return "transform_crs"; }

  // multi-threading
  LASRtransformcrs* clone() const override { return new LASRtransformcrs(*this); };

private:
  struct Deleter { void operator()(OGRCoordinateTransformation* t) const { OGRCoordinateTransformation::DestroyCT(t); } };
  struct Source
  {
    Source(const CRS& crs) : crs(crs) {};
    Source(const Source& other); // multi-threading
    Source(Source&&) = default;
    CRS crs;
    std::unique_ptr<OGRCoordinateTransformation, Deleter> transform;
  };

  void add_source(const CRS& crs);

private:
  std::vector<Source> sources;     // One per CRS of the files. The first one is the CRS received
  std::map<std::string, int> files; // Index of the source of each file if they are not all in the same CRS
  int current = 0;                 // Source of the current chunk
  CRS target_crs;
  bool transform_z = false;
  double xoffset = NAN;
  double yoffset = NAN;
  double margin = 0;                       // The points are rounded. Also the scale factor in a new unit
  double extent[4] = {NAN, NAN, NAN, NAN}; // Reprojected extent
};

#endif
