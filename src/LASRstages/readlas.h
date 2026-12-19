#ifndef LASRREADLAS_H
#define LASRREADLAS_H

#include "Stage.h"

class LASio;

class LASRlasreader: public Stage
{
public:
  LASRlasreader();
  ~LASRlasreader();
  bool process(Header*& header) override;
  bool process(Point*& point) override;
  bool process(PointCloud*& las) override;
  bool set_chunk(Chunk& chunk) override;
  bool need_points() const override { return false; };
  bool is_streamable() const override { return true; };
  std::string get_name() const override { return "reader_las"; }
  void clear(bool) override;

  // multi-threading
  bool is_parallelized() const override { return true; }; // concurrent-points: the LAZ files are decoded in parallel
  LASRlasreader* clone() const override { return new LASRlasreader(*this); };

private:
  Header* header; // ownwed only in streaming mode
  bool streaming;
  LASio* lasio;
  uint64_t head;
  uint64_t kept;
  uint64_t nread; // streaming mode: points read so far, to throttle the progress bar
};

#endif
