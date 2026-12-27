#include "writelas.h"

#include "LASio.h"

LASRlaswriter::LASRlaswriter()
{
  lasio = nullptr;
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
  precision = stage.value("precision", 0.0); // 0 auto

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

  if (precision < 0)
  {
    last_error = "Invalid precision for LAS format";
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

      if (!lasio->write_point(p) && precision > 0)
      {
        last_error = "coordinates cannot be stored on 32 bits with this precision";
        return false;
      }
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

  if (precision > 0)
  {
    const double min[3] = {h.min_x, h.min_y, h.min_z};
    const double max[3] = {h.max_x, h.max_y, h.max_z};
    for (int i = 0 ; i < 3 ; i++)
    {
      Attribute& attr = h.schema.attributes[AttributeCore::X + i];
      attr.scale_factor = precision;

      // Coordinates are stored on 32 bits. Move the offset if they are too far from it for this precision
      double dist = std::max(std::fabs(min[i] - attr.value_offset), std::fabs(max[i] - attr.value_offset));
      if (dist/precision > INT32_MAX/2) attr.value_offset = std::round((min[i] + max[i])/2);
    }
  }

  try
  {
    lasio = new LASio();
    lasio->init(&h);
    lasio->set_copc_max_depth(copc_depth);
    lasio->set_copc_density(copc_density);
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
