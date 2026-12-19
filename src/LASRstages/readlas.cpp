#include "readlas.h"

#include "LASio.h"
#include "lasmessage.hpp"
#include "print.h"

#include <string>
#include <cctype>
#include <cstdlib>

// Defined in lasmessage.cpp: indents the continuation lines of a multiline message
void format_message(std::string& messsage, unsigned multiline_ident, bool append_trailing_lf);

// LASlib message handler: forwards LASlib messages to lasR's thread safe print(), warning() and
// eprint() (Rprintf/REprintf if compiled with R). warning() and eprint() add their own
// 'WARNING: ' and 'ERROR: ' prefixes.
static void lasr_las_message_handler(LAS_MESSAGE_TYPE type, const char* msg, void* user_data)
{
  (void)user_data;
  std::string message(msg);
  switch (type)
  {
  case LAS_DEBUG:
  case LAS_VERY_VERBOSE:
  case LAS_VERBOSE:
  case LAS_INFO:
    print("%s\n", message.c_str());
    break;
  case LAS_WARNING:
    format_message(message, 9, true);  // strlen("WARNING: ")
    warning("%s", message.c_str());
    break;
  case LAS_SERIOUS_WARNING:
    message = "SERIOUS: " + message;
    format_message(message, 9, true);
    warning("%s", message.c_str());
    break;
  case LAS_ERROR:
    format_message(message, 7, true);  // strlen("ERROR: ")
    eprint("%s", message.c_str());
    break;
  case LAS_FATAL_ERROR:
    message = "FATAL: " + message;
    format_message(message, 7, true);
    eprint("%s", message.c_str());
    break;
  case LAS_QUIET:
    break;
  }
}

// Registered once at library load, before any LASlib call
static const bool lasr_las_message_handler_registered = []() {
  set_las_message_handler(&lasr_las_message_handler);
  return true;
}();

LASRlasreader::LASRlasreader()
{
  header = nullptr;
  lasio = nullptr;
  streaming = true;
  head = 0;
  kept = 0;
  nread = 0;
}

bool LASRlasreader::set_chunk(Chunk& chunk)
{
  Stage::set_chunk(chunk);

  // New chunk -> new reader for a new file. We can delete the previous reader and build a new one
  if (lasio)
  {
    lasio->close();
    delete lasio;
    lasio = nullptr;
  }

  // Filter 'head n': the reader stops after n points.
  head = 0;
  kept = 0;
  nread = 0;
  for (const auto& filter : filters)
  {
    size_t start = filter.find_first_not_of(" \t");
    if (start == std::string::npos || filter.compare(start, 5, "head ") != 0) continue;

    const char* s = filter.c_str() + start + 5;
    while (*s == ' ' || *s == '\t') s++;
    char* end = nullptr;
    unsigned long long n = std::isdigit((unsigned char)*s) ? std::strtoull(s, &end, 10) : 0;
    if (end) while (*end == ' ' || *end == '\t') end++;
    if (n == 0 || *end != '\0')
    {
      last_error = "invalid filter '" + filter + "': expected 'head n' with n > 0";
      return false;
    }
    head = (uint64_t)n;
  }

  lasio = new LASio();
  lasio->set_threads(ncpu);

  try
  {
    lasio->query(
        chunk.main_files,
        chunk.neighbour_files,
        chunk.xmin,
        chunk.ymin,
        chunk.xmax,
        chunk.ymax,
        chunk.buffer,
        chunk.shape == ShapeType::CIRCLE,
        filters);
  }
  catch (const std::exception& e)
  {
    last_error = e.what();
    return false;
  }

  return true;
}

bool LASRlasreader::process(Header*& header)
{
  // LASRlasreader is responsible for populating the header.
  // It is called first before LASRlasreader::process(Point) (streaming) or LASRlasreader::process(LAS) (in memory)
  // If the point is null then we create one Header. This object own the Header
  if (header != nullptr) return true;

  header = new Header;
  lasio->populate_header(header);

  this->header = header;

  return true;
}

// Streaming mode
bool LASRlasreader::process(Point*& point)
{
  if (point == nullptr)
  {
    point = new Point(&header->schema);

    // #168: first point of the chunk, initialize the progress bar of the stream
    progress->reset();
    progress->set_total(header->number_of_point_records);
    progress->set_prefix("Pipeline (streaming)");
  }

  if ((++nread & 8191) == 0)
  {
    progress->update(lasio->p_count());
    progress->show();
  }

  // 'head n': enough points were read. In streaming mode this triggers a stop
  if (head > 0 && kept >= head)
  {
    delete point;
    point = nullptr;
    progress->done();
    return true;
  }

  do
  {
    if (lasio->read_point(point))
    {
      if (point->inside_buffer(xmin, ymin, xmax, ymax, circular))
        point->set_buffered();
    }
    else
    {
      // In streaming mode this triggers a stop
      delete point;
      point = nullptr;
      progress->done();
    }
  } while (point != nullptr && pointfilter.filter(point));

  if (point != nullptr) kept++;

  return true;
}

// In memory mode
bool LASRlasreader::process(PointCloud*& las)
{
  if (las != nullptr) { delete las; las = nullptr; }
  if (las == nullptr) las = new PointCloud(header);

  streaming = false;

  progress->reset();
  progress->set_total(header->number_of_point_records);
  progress->set_prefix("read_las");

  Point p(&header->schema);
  uint64_t k = 0;

  while (lasio->read_point(&p))
  {
    if ((++k & 1023) == 0)
    {
      progress->update(lasio->p_count());
      progress->show();
      #ifdef USING_R
      progress->check_interrupt(true);
      #endif
    }

    if (progress->interrupted()) break;
    if (pointfilter.filter(&p)) continue;
    if (p.inside_buffer(xmin, ymin, xmax, ymax, circular)) p.set_buffered();
    if (!las->add_point(p)) return false;
    if (head > 0 && ++kept >= head) break;
  }

  progress->done();
  if (verbose && !lasio->get_decoding().empty()) print(" Decoding %s\n", lasio->get_decoding().c_str());
  if (verbose) print(" Number of point read %d\n", las->npoints);

  if (verbose) print("Building a spatial index\n");
  las->update_header();

  return true;
}

LASRlasreader::~LASRlasreader()
{
  if (lasio)
  {
    lasio->close();
    delete lasio;
    lasio = nullptr;
  }
}

void LASRlasreader::clear(bool)
{
  // Called at the end of the pipeline. We can delete the header
  if (streaming && header)
  {
    delete header;
    header = nullptr;
  }
}