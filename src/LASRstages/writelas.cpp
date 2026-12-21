#include "writelas.h"

#include "LASio.h"
#include "FileCollection.h"

LASRlaswriter::LASRlaswriter()
{
  lasio = nullptr;
  experimental = false;
  ctg_npoints = 0;
}

LASRlaswriter::~LASRlaswriter()
{
  if (lasio)
  {
    // # nocov start
    warning("internal error: please report, a LASwriter is still opened when destructing LASRlaswriter. The LAS or LAZ file written may be corrupted\n");
    try { lasio->close(); } catch (...) {} // a destructor must not throw
    delete lasio;
    lasio = nullptr;
    // # nocov end
  }
}

bool LASRlaswriter::set_parameters(const nlohmann::json& stage)
{
  keep_buffer = stage.value("keep_buffer", false);
  copc_density = stage.value("density", 256);
  copc_depth = stage.value("max_depth", -1);
  version_minor = stage.value("version", 0xFF); // 0xFF auto-detect
  point_format = stage.value("pdrf", 0xFF);
  experimental = stage.value("experimental_writer", false);

  // Extent of the point cloud once processed by the previous stages
  extent[0] = xmin; extent[1] = ymin; extent[2] = xmax; extent[3] = ymax;

  if (version_minor != 0xFF && version_minor > 4)
  {
    last_error = "Invalid version for LAS format";
    return false;
  }

  if (point_format != 0xFF && point_format > 10)
  {
    last_error = "Invalid point data format for LAS format";
    return false;
  }

  return true;
}


bool LASRlaswriter::set_input_file_name(const std::string& file)
{
  ifile = file;
  ofile = make_output_name(ifile);

  return true;
}

bool LASRlaswriter::set_output_file(const std::string& file)
{
  template_filename = file;
  clean_copc_ext(template_filename);

  if (!has_name_tag(file))
  {
    merged = true;
  }

  return true;
}

bool LASRlaswriter::process(Point*& p)
{
  // In streaming mode the point is owned by reader_las. Desallocating it stops the pipeline
  if (p == nullptr) return true;
  if (p->get_deleted()) return true;

  // No writer initialized? Create a writer.
  if (!lasio->is_opened())
  {
    try
    {
      lasio->create(ofile);
      written.push_back(ofile);
    }
    catch (const std::exception& e)
    {
      last_error = e.what();
      return false;
    }
  }

  //  If the point in not in the buffer we can write it
  if (keep_buffer || !p->inside_buffer(xmin, ymin, xmax, ymax, circular))
  {
    if (!pointfilter.filter(p))
    {
      // If we write in a merged file the points may come from different file formats
      /*if (merged)
       {
       if (p->quantizer->x_offset != offsets[0] || p->quantizer->x_scale_factor != scales[0])
       {
       double coordinate = (p->get_x() - offsets[0])/scales[0];
       p->set_X(I32_QUANTIZE(coordinate));
       }

       if (p->quantizer->y_offset != offsets[1] || p->quantizer->y_scale_factor != scales[1])
       {
       double coordinate = (p->get_y() - offsets[1])/scales[1];
       p->set_Y(I32_QUANTIZE(coordinate));
       }

       if (p->quantizer->z_offset != offsets[2] || p->quantizer->z_scale_factor != scales[2])
       {
       double coordinate = (p->get_z() - offsets[2])/scales[2];
       p->set_Z(I32_QUANTIZE(coordinate));
       }
       }*/

      lasio->write_point(p);
    }
  }

  return true;
}

bool LASRlaswriter::process(PointCloud*& las)
{
  progress->reset();
  progress->set_prefix("Write LAS");
  progress->set_total(las->npoints);

  Point* p;
  while (las->read_point())
  {
    p = &las->point;
    if (!process(p))
      return false; // # nocov

    (*progress)++;
    progress->show();
    if (progress->interrupted()) break;
  }

  progress->done();
  return true;
}

bool LASRlaswriter::process(FileCollection*& ctg)
{
  ctg_npoints = ctg->get_npoints();
  return true;
}

bool LASRlaswriter::set_header(Header*& header)
{
  // We are receiving a new header because a reader start reading a new file

  // If we still have an interface this means that we are merging multiple files
  // We don't need to create a new writer.
  if (lasio)
  {
    lasio->reset_accessor();
    return true;
  }

  // Use a tmp copy of the header to force some option without modifying the original header
  Header h = *header;
  h.signature = "LASF";
  h.point_data_format = point_format;
  h.version_minor = version_minor;

  // Where the experimental COPC writer expects the points: in the chunk or, if everything is
  // written in one file, in the extent. The previous stages may have moved them.
  h.min_x = merged ? extent[0] : xmin;
  h.min_y = merged ? extent[1] : ymin;
  h.max_x = merged ? extent[2] : xmax;
  h.max_y = merged ? extent[3] : ymax;
  if (merged && ctg_npoints > 0) h.number_of_point_records = ctg_npoints;

  try
  {
    lasio = new LASio();
    lasio->init(&h);
    lasio->set_copc_max_depth(copc_depth);
    lasio->set_copc_density(copc_density);
    lasio->set_copc_experimental(experimental);
  }
  catch (const std::exception& e)
  {
    last_error = e.what();
    return false;
  }

  return true;
}

bool LASRlaswriter::set_chunk(Chunk& chunk)
{
  Stage::set_chunk(chunk.xmin, chunk.ymin, chunk.xmax, chunk.ymax);
  if (chunk.buffer == 0) keep_buffer = true;
  circular = chunk.shape == ShapeType::CIRCLE;
  return true;
}

void LASRlaswriter::clear(bool last)
{
  // In clear we are testing:
  // - is it the last call to clear? If yes we can clear everything
  // - are we writing in merge mode? If yes we need to keep the LASwriter. Otherwise we can clean
  //   a new writer will be created at next iteration
  if (!merged || last)
  {
    if (lasio)
    {
      // LASlib throws when the file cannot be finalized: release the writer, then report the error
      std::string error;
      try { lasio->close(); } catch (const std::exception& e) { error = e.what(); }
      delete lasio;
      lasio = nullptr;
      if (!error.empty()) throw std::runtime_error(error);
    }
  }
}

void LASRlaswriter::clean_copc_ext(std::string& path)
{
  const std::string suffix = ".copc.las";
  const std::string toRemove = ".copc";

  // Check if the path ends with .copc.las
  if (path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
  {
    path.erase(path.size() - suffix.size(), toRemove.size()); // Remove .copc
  }
}
