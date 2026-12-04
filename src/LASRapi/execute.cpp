// R
#ifdef USING_R
  #define STRICT_R_HEADERS
  #define R_NO_REMAP 1
  #include <R.h>
  #include <Rinternals.h>

  /*#ifndef _WIN32
    #define CSTACK_DEFNS 1
    #include <Rinterface.h> // R_CStackLimit
  #else
    extern __declspec(dllimport) uintptr_t R_CStackLimit; // C stack limit
  #endif*/
#endif

#include <memory>
#include <vector>
#include <iostream>
#include <fstream>
#include <stdexcept>

#include "api.h"
#include "openmp.h"
#include "error.h"
#include "print.h"

#include "Engine.h"
#include "FileCollection.h"

#include "DrawflowParser.h"
#include "nlohmann/json.hpp"

namespace api
{

ReturnType execute(const std::string& config_file)
{
  // Open the JSON file
  std::ifstream fjson(config_file);
  if (!fjson.is_open())
  {
    #ifdef USING_R
      throw std::runtime_error("Could not open the json file containing the pipeline");
    #elif defined(USING_PYTHON)
      eprint("Could not open the json file containing the pipeline");
      return std::make_pair(false, nlohmann::json{});
    #else
      eprint("Could not open the json file containing the pipeline");
      return false;
    #endif
  }

  nlohmann::json json;
  fjson >> json;

  // The json file is maybe a file produce by Drawflow. It must be converted into something
  // understandable by lasR. This is an experimental layer of compatibility for:
  // https://github.com/r-lidar-lab/lasRui
  if (json.contains("drawflow"))
  {
    json = DrawflowParser::parse(json);
  }

  // The JSON file is made of the processing options and the pipeline
  nlohmann::json processing_options = json["processing"];
  nlohmann::json json_pipeline = json["pipeline"];

  // Parse the processing options
  std::vector<int> ncpu = get_vector<int>(processing_options["ncores"]);
  if (ncpu.size() == 0) ncpu.push_back(std::ceil((float)omp_get_num_threads()/2));
  std::string strategy = processing_options.value("strategy", "concurrent-points");
  bool progrss = processing_options.value("progress", true);
  bool verbose = processing_options.value("verbose", false);
  double chunk_size = processing_options.value("chunk", 0.0);

  // Optional log files
  std::string progress_file = processing_options.value("progress_file", "");
  std::string log_file = processing_options.value("log_file", "");
  std::string profile_file = processing_options.value("profile_file", "");

  // Log file: is opened once for the time of the processing and we append content to log
  // informations
  FILE* flog = NULL;
  if (!log_file.empty())
  {
    flog = fopen(log_file.c_str(), "w");
    if (flog == NULL) throw std::runtime_error("Failed to open log file");
  }

  // Progress file: is opened and closed each time we update the main progress bar
  auto write_progress = [](const std::string& filename, float percent)
  {
    if (filename.empty()) return;
    std::ofstream f(filename, std::ios::trunc); // overwrite
    if (!f) throw std::runtime_error("Cannot open progress file: " + filename);
    f<< percent*100;
    return;
  };

  // Profile file: is handled by the Engine to benchmark proccessing times.

  // build_catalog() has been added at R level because there are some subtleties to handle LAS
  // and FileCollection object from lidR. If build_catalog is missing: add it because we are using
  // an API that is not R.
  // TODO: I don't know if these lines of code are still useful and relevant since v0.17 with the new
  // C++ API. `build_catalog` is added by the C++ API. Maybe for lasRui?? Not sure!!
  if (json_pipeline.empty() || json_pipeline[0]["algoname"] != "build_catalog")
  {
    nlohmann::json build_catalog = {
      {"algoname", "build_catalog"},
      {"files", processing_options["files"]},
      {"buffer", processing_options.value("buffer", 0)},
      {"uid", "6275696c645f636174616c6f67"},
      {"output", ""},
      {"filter", ""}
    };
    json_pipeline.insert(json_pipeline.begin(), build_catalog);
  }

  bool independent_files = processing_options.value("independent_files",
      json_pipeline[0].value("independent_files", false));
  if (independent_files && (processing_options.value("buffer", 0.0) != 0 || chunk_size != 0))
    throw std::invalid_argument("independent_files requires buffer = 0 and chunk = 0");
  json_pipeline[0]["independent_files"] = independent_files;

  // Check some multithreading stuff
  if (ncpu[0] > available_threads())
  {
    warning("Number of cores requested %d but only %d available\n", ncpu[0], available_threads());
    ncpu[0] = available_threads();
  }
  int ncpu_outer_loop = 1; // concurrent files
  int ncpu_inner_loops = 1; // concurrent points
  if (strategy == "concurrent-points") ncpu_inner_loops = ncpu[0];
  if (strategy == "concurrent-files") ncpu_outer_loop = ncpu[0];
  if (strategy == "nested")
  {
    if (ncpu.size() < 2) throw "Using nested strategy requires an array of two numbers in 'ncores'";

    ncpu_outer_loop = ncpu[0];
    ncpu_inner_loops = ncpu[1];
  }
#ifndef _OPENMP
  // Without OpenMP files cannot be processed concurrently but the reader can still decode LAZ
  // with std::thread: fold the outer loop into the inner one.
  if (ncpu_outer_loop > 1)
  {
    if (ncpu_outer_loop > ncpu_inner_loops) ncpu_inner_loops = ncpu_outer_loop;
    ncpu_outer_loop = 1;
  }
#endif
  if (ncpu_outer_loop > 1 && ncpu_inner_loops > 1) omp_set_max_active_levels(2); // nested

  //#ifdef USING_R
  //uintptr_t original_CStackLimit = R_CStackLimit;
  //#endif

    Engine pipeline;

    if (!pipeline.parse(json_pipeline, progrss))
    {
      throw std::runtime_error(last_error);
    }

    bool use_rcapi = pipeline.use_rcapi();
    bool is_parallelized = pipeline.is_parallelized();      // concurrent-points
    bool is_parallelizable = pipeline.is_parallelizable();  // concurrent-files

    FileCollection* lascatalog = pipeline.get_catalog(); // the pipeline owns the catalog

    int n = lascatalog->get_number_chunks();

    if (n == 1 && ncpu_outer_loop > 1)
      std::swap(ncpu_outer_loop, ncpu_inner_loops);

    // Check some multi-threading stuff
    if (ncpu_outer_loop > n) ncpu_outer_loop = n;
    if (!is_parallelized && ncpu_inner_loops > 1) ncpu_inner_loops = 1;
    if (!is_parallelizable && ncpu_outer_loop > 1)
    {
      ncpu_inner_loops = ncpu_outer_loop;
      ncpu_outer_loop = 1;
      warning("This pipeline is not parallizable using 'concurrent-files' strategy.\n");
    }

    if (use_rcapi && ncpu_outer_loop > 1)
    {
      // The R's C stack is now unprotected — the work with R C API becomes more dangerous
      // but we can run parallel stuff without strange problems like: C stack usage is too close to the limit
      // It is supposed to be safe because every single call to the R's C API is protected in a critical section
      // https://stats.blogoverflow.com/2011/08/using-openmp-ized-c-code-with-r/
      // https://stat.ethz.ch/pipermail/r-devel/2007-June/046207.html
      //R_CStackLimit=(uintptr_t)-1;
      ncpu_inner_loops = ncpu_outer_loop;
      ncpu_outer_loop = 1;
      warning("This pipeline is not parallizable using 'concurrent-files' strategy because of stage(s) that imply injected R code\n");
    }

    pipeline.set_verbose(verbose);
    pipeline.set_ncpu(ncpu_inner_loops);
    pipeline.set_ncpu_concurrent_files(ncpu_outer_loop);

    log(flog, verbose, "File processing options:\n");
    log(flog, verbose, "  Read points: %s\n", pipeline.need_points() ? "true" : "false");
    log(flog, verbose, "  Streamable: %s\n", pipeline.is_streamable() ? "true" : "false");
    log(flog, verbose, "  Buffer: %.1lf\n", pipeline.need_buffer());
    log(flog, verbose, "  Concurrent files: %d\n", ncpu_outer_loop);
    log(flog, verbose, "  Concurrent points: %d\n", ncpu_inner_loops);
    log(flog, verbose, "  Chunks: %d\n", n);
    log(flog, verbose, "\n");

    // Initialize progress bars
    Progress progress;
    progress.set_prefix("Overall");
    progress.set_total(n);
    progress.set_display(progrss);
    progress.set_ncpu(ncpu_outer_loop);
    progress.create_subprocess();

    pipeline.set_progress(&progress);

    // Pre-run processes the FileCollection
    // write_vpc() and write_lax() are the only stage that can processed the FileCollection
    if (!pipeline.pre_run())
    {
      throw std::runtime_error(last_error);
    }

    progress.show();

    bool failure = false;
    int k = 0;

    #pragma omp parallel num_threads(ncpu_outer_loop)
    {
      try
      {
        // We need a copy of the pipeline. The copy constructor of the pipeline and stages
        // ensure that shared resources are protected (such as connections to output files)
        // and private data are copied.
        Engine private_pipeline(pipeline);

        #pragma omp for schedule(dynamic)
        for (int i = 0 ; i < n ; ++i)
        {
          // We cannot exit a parallel loop easily. Instead we can rather run the loop until the end
          // skipping the processing
          if (failure) continue;
          if (progress.interrupted()) continue;

          // We query the chunk i (thread safe)
          Chunk chunk;
          if (!lascatalog->get_chunk(i, chunk))
          {
            failure = true;
            continue;
          }

          // chunk.is_empty() is a special case when processing with a query that fall outside the
          // collection of files. This fixes #161 and prevent a failure when only a warning is necessary
          //
          // !chunk.process: the chunk is not flagged "process", it is a file that is only used as buffer
          // we can skip the processing. This is a compatibility mode for lidR and LAScatalog. How
          // to assign the flag is not documented. This is not part of public tools. By default they
          // are all flagged for processing
          if (chunk.is_empty() || !chunk.process)
          {
            #pragma omp critical (progressupdate)
            {
              k++;
              progress.update(k, true);
              progress.show();
              write_progress(progress_file, progress.get_percentage());
            }

            if (chunk.is_empty())
              log(flog, verbose, "Processing chunk %d/%d: empty chunk skipped\n", i+1, n);
            else
              log(flog, verbose, "Chunk %d is flagged for not being processed. Skipped.\n", i+1);

            continue;
          }

          log(flog, verbose, "Processing chunk %d/%d in thread %d: %s\n", i+1, n, omp_get_thread_num(), chunk.name.c_str()); // # nocov

          // An exception must not leave an iteration of an 'omp for' loop (std::terminate()): LASlib
          // throws its errors (std::runtime_error), lasR may throw std::string.
          try
          {
            // set_chunk() initialize the region we are working with which is a sub-part of the
            // overall processed region
            if (!private_pipeline.set_chunk(chunk))
            {
              failure = true;
              continue;
            }

            // run() does execute the pipeline. This is encapsulated but at the end each stage
            // is supposed to contains the data for the current chunk and optionally write the
            // result into a file
            if (!private_pipeline.run())
            {
              failure = true;
              continue;
            }
          }
          catch (const std::exception& e)
          {
            #pragma omp critical (lasr_last_error)
            {
              last_error = e.what();
            }
            log(flog, verbose, "ERROR: %s\n", e.what());
            failure = true;
            continue;
          }
          catch (const std::string& e)
          {
            #pragma omp critical (lasr_last_error)
            {
              last_error = e;
            }
            log(flog, verbose, "ERROR: %s\n", e.c_str());
            failure = true;
            continue;
          }

          #pragma omp critical (progressupdate)
          {
            k++;
            progress.update(k, true);
            progress.show();
            write_progress(progress_file, progress.get_percentage());
          }

          log(flog, verbose, "Chunk %d completed\n", i+1);
        }

        // We are outside the main loop. We can clear the pipeline with last = true;
        // Pipelines can do something special or not (such a freeing resource) at the very end of
        // the process.
        private_pipeline.clear(true);

        // We have multiple pipelines and each processed some chunks and each have a partial
        // output. We reduce in the main pipeline. To preserve the ordering of the output we
        // need to call sort() outside the parallel region later (L314)
        #pragma omp critical
        {
          pipeline.merge(private_pipeline);
        }
      }
      catch (std::string e)
      {
        last_error = e;
        log(flog, verbose, "ERROR: %s\n", last_error.c_str());
        failure = true;
      }
      catch (const std::exception& e)
      {
        // LASlib throws std::runtime_error on errors. An exception must not escape the parallel region.
        #pragma omp critical (lasr_last_error)
        {
          last_error = e.what();
        }
        log(flog, verbose, "ERROR: %s\n", e.what());
        failure = true;
      }
    }

    // We are no longer in the parallel region we can return to R by allocating safely
    // some R memory
    //#ifdef USING_R
    //R_CStackLimit = original_CStackLimit;
    //#endif

    progress.done(true);

    // closing log files
    if (flog)
    {
      fclose(flog);
      flog = NULL;
    }

    if (failure)
    {
      throw std::runtime_error(last_error);
    }

    pipeline.sort();

    if (!pipeline.finalize())
    {
      throw std::runtime_error(last_error);
    }

    pipeline.profiler.write(profile_file);

    #ifdef USING_R
        return pipeline.to_R();
    #elif defined(USING_PYTHON)
        nlohmann::json ans = pipeline.to_json();
        return std::make_pair(true, ans); // For Python, return rich results directly
    #else
        // Placeholder with no real implementation yet.
        nlohmann::json ans = pipeline.to_json();
        if (!ans.empty()) {
            std::cout << ans.dump(4) << std::endl;
        }
        return true;
    #endif
}


PipelineInfo pipeline_info(const std::string& config_file)
{
  std::ifstream fjson(config_file);
  if (!fjson.is_open())
  {
    throw std::runtime_error("Could not open the json file containing the pipeline");
  }

  nlohmann::json json;
  fjson >> json;

  nlohmann::json json_pipeline = json["pipeline"];
  Engine pipeline;
  if (!pipeline.parse(json_pipeline))
  {
    throw std::runtime_error(last_error);
  }

  PipelineInfo info;
  info.streamable      = pipeline.is_streamable();
  info.read_points     = pipeline.need_points();
  info.buffer          = pipeline.need_buffer();
  info.parallelizable  = pipeline.is_parallelizable();
  info.parallelized    = pipeline.is_parallelized();
  info.use_rcapi       = pipeline.use_rcapi();

  return info;
}


} // namespace api
