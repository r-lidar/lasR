#ifndef LASCALLBACK_H
#define LASCALLBACK_H

#ifdef USING_R

#include "Stage.h"
#include <vector>

class LASRcallback : public Stage
{
public:
  LASRcallback();
  bool set_chunk(Chunk& chunk) override;
  bool process(PointCloud*& las) override;
  SEXP to_R() override;
  bool set_parameters(const nlohmann::json&) override;
  std::string get_name() const override { return "callback";  }
  bool use_rcapi() const override { return true; };

  // multi-threading
  LASRcallback* clone() const override { LASRcallback* p = new LASRcallback(*this); p->owns_ans = false; return p; };
  void merge(const Stage* other) override;
  void sort(const std::vector<int>& order) override;

private:
  bool modify;
  bool drop_buffer;
  std::string select;
  std::vector<std::string> filenames;
  SEXP fun;
  SEXP args;
  SEXP ans;
  bool owns_ans = true;       // false in a clone as long as it shares 'ans' with the main pipeline
  std::vector<int> chunk_ids; // chunk id of each element of 'ans'
  bool has_output = false;    // at least one chunk returned something else than an updated data.frame

  enum attributes{X, Y, Z, I, T, RN, NOR, SDF, EoF, CLASS, SYNT, KEYP, WITH, OVER, UD, SA, PSID, R, G, B, NIR, CHAN, BUFF};
};


#elif defined(USING_PYTHON)

#include "Stage.h"
#include <string>
#include <vector>
#include <pybind11/pybind11.h>

namespace lasr_python_callback
{
  std::string register_callback(pybind11::object callable, pybind11::tuple args);
}

class LASRcallback : public Stage
{
public:
  LASRcallback() = default;
  bool process(PointCloud*& las) override;
  bool set_parameters(const nlohmann::json&) override;
  std::string get_name() const override { return "callback";  }
  bool is_parallelizable() const override { return false; }

  LASRcallback* clone() const override { return new LASRcallback(*this); };

private:
  bool modify = true;
  bool drop_buffer = false;
  std::string select;
  std::string callback_id;
};

#else
#pragma message("LASRcallback skipped: cannot be compiled without R")
#endif

#endif
