# Topography.las is in NAD83(CSRS) / MTM zone 7 (EPSG:2949). Expected values from gdaltransform/cs2cs
f <- system.file("extdata", "Topography.las", package = "lasR")
m <- system.file("extdata", "Megaplot.las", package = "lasR") # NAD83 / UTM zone 17N

read_crs   <- function(f) exec(summarise(), on = f, noread = TRUE)$crs
read_epsg  <- function(f) exec(summarise(), on = f, noread = TRUE)$epsg
read_range <- function(f) exec(callback(function(d) sapply(d, range), expose = "xyz"), on = f, noread = TRUE)
first      <- function(p, f) exec(p + callback(function(d) d[1,], expose = "xyz", no_las_update = TRUE), on = f)

# EPSG:2949+5773, NAD83(CSRS) / MTM zone 7 + EGM96 height (projinfo -o WKT1_GDAL)
mtm7_egm96 <- 'COMPD_CS["NAD83(CSRS) / MTM zone 7 + EGM96 height",PROJCS["NAD83(CSRS) / MTM zone 7",GEOGCS["NAD83(CSRS)",DATUM["NAD83_Canadian_Spatial_Reference_System",SPHEROID["GRS 1980",6378137,298.257222101,AUTHORITY["EPSG","7019"]],AUTHORITY["EPSG","6140"]],PRIMEM["Greenwich",0,AUTHORITY["EPSG","8901"]],UNIT["degree",0.0174532925199433,AUTHORITY["EPSG","9122"]],AUTHORITY["EPSG","4617"]],PROJECTION["Transverse_Mercator"],PARAMETER["latitude_of_origin",0],PARAMETER["central_meridian",-70.5],PARAMETER["scale_factor",0.9999],PARAMETER["false_easting",304800],PARAMETER["false_northing",0],UNIT["metre",1,AUTHORITY["EPSG","9001"]],AXIS["Easting",EAST],AXIS["Northing",NORTH],AUTHORITY["EPSG","2949"]],VERT_CS["EGM96 height",VERT_DATUM["EGM96 geoid",2005,AUTHORITY["EPSG","5171"]],UNIT["metre",1,AUTHORITY["EPSG","9001"]],AXIS["Gravity-related height",UP],AUTHORITY["EPSG","5773"]]]'
mtm7 <- substr(mtm7_egm96, regexpr("PROJCS[", mtm7_egm96, fixed = TRUE), regexpr(",VERT_CS[", mtm7_egm96, fixed = TRUE) - 1)

test_that("transform_crs reprojects X and Y",
{
  # printf "273357.14825 5274359.97850" | gdaltransform -s_srs EPSG:2949 -t_srs EPSG:32619 (or EPSG:4326)
  src <- first(reader(), f)
  expect_equal(c(src$X, src$Y), c(273357.14825, 5274359.97850))

  utm <- first(reader() + transform_crs(32619), f)
  expect_equal(c(utm$X, utm$Y, utm$Z), c(355829.908125, 5274476.545107, src$Z), tolerance = 1e-9)

  wkt <- 'GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563]],PRIMEM["Greenwich",0],UNIT["degree",0.0174532925199433],AXIS["Latitude",NORTH],AXIS["Longitude",EAST],AUTHORITY["EPSG","4326"]]'
  for (crs in list(4326, wkt))
  {
    geo <- first(reader() + transform_crs(crs), f)
    expect_lt(max(abs(c(geo$X, geo$Y) - c(-70.91822466, 47.60765181))), 1e-7)
  }

  # No point rounded to the new scale falls outside the chunk
  expect_equal(exec(reader() + transform_crs(4326) + summarise(), on = f)$npoints, 73403)

  out <- tempfile(fileext = ".las")
  exec(reader() + transform_crs(4326) + write_las(out), on = f)
  expect_equal(read_epsg(out), 4326L)
  expect_equal(read_range(out)[, "Z"], read_range(f)[, "Z"])
})

test_that("transform_crs fails with an invalid target CRS or without source CRS",
{
  expect_error(exec(reader() + transform_crs(12) + summarise(), on = f), "EPSG:12")
  expect_error(exec(reader() + transform_crs(5773) + summarise(), on = f), "2D or 3D")
  expect_error(exec(reader() + transform_crs(4978) + summarise(), on = f), "geocentric")
  expect_error(exec(reader() + transform_crs(4326) + summarise(), on = system.file("extdata", "nocrs.las", package = "lasR")), "have a CRS")

  # The poles are outside the domain of EPSG:3857. The cloud is still readable after the error
  las <- read_cloud(f)
  pole <- callback(function(d) { d$Y[70000] <- 90; d }, expose = "xy")
  expect_error(exec(transform_crs(4326) + pole + transform_crs(3857), on = las), "cannot be reprojected")
  expect_equal(exec(summarise(), on = las)$npoints, 73403)
})

test_that("transform_crs gives the reprojected extent to the next stages",
{
  # The raster is allocated in the target CRS and contains all the points
  skip_if_not_installed("terra")

  tif <- tempfile(fileext = ".tif")
  exec(reader() + transform_crs(32619) + rasterize(10, "count", ofile = tif), on = f)
  r <- terra::rast(tif)
  expect_equal(as.vector(terra::ext(r)), c(xmin = 355820, xmax = 356130, ymin = 5274460, ymax = 5274760))
  expect_equal(sum(terra::values(r), na.rm = TRUE), 73403)

  # The 20 m buffer of triangulate() is converted to degrees, otherwise the raster would be huge
  tif <- tempfile(fileext = ".tif")
  exec(reader() + transform_crs(4326) + triangulate() + rasterize(0.0002, "max", ofile = tif), on = f)
  expect_lt(terra::ncell(terra::rast(tif)), 1000)
  # The chunk of a query is inside this extent whatever the resolution
  r <- exec(reader_rectangles(273400, 5274400, 273405, 5274405) + transform_crs(32619) + rasterize(0.01, "count"), on = f)
  expect_equal(sum(terra::values(r), na.rm = TRUE), 14)
})

test_that("transform_crs resets the spatial index",
{
  # The second local_maximum() must not search with the index built before the points moved
  p <- transform_crs(32619) + local_maximum(5)
  ref <- exec(p, on = m)
  ans <- exec(local_maximum(3) + p, on = m)
  expect_equal(nrow(ans[[2]]), nrow(ref))
})

test_that("transform_crs reprojects float coordinates",
{
  # printf "%s\n" "-121.0858002 -24.70170021" | gdaltransform -s_srs EPSG:4326 -t_srs EPSG:3857
  pcd <- system.file("extdata", "pcd_ascii.pcd", package = "lasR")
  p <- reader() + set_crs(4326) + transform_crs(3857)
  ans <- first(p, pcd)
  expect_lt(max(abs(c(ans$X, ans$Y) - c(-13479209.6205601, -2839149.45508738))), 0.01)

  las <- tempfile(fileext = ".las")
  exec(p + write_las(las), on = pcd)
  expect_equal(c(first(reader(), las)$X, first(reader(), las)$Y), c(ans$X, ans$Y))

  bin <- tempfile(fileext = ".pcd")
  exec(p + write_pcd(bin, binary = TRUE), on = system.file("extdata", "pcd_binary.pcd", package = "lasR"))
  expect_equal(exec(summarise(), on = bin)$npoints, 69977)
  expect_lt(first(reader(), bin)$X, -13e6)
})

test_that("transform_crs transforms Z if the target CRS describes the heights",
{
  # Nothing says what the heights of Topography.las are
  expect_error(exec(reader() + transform_crs(4979) + summarise(), on = f), "does not")

  # printf "273357.14825 5274359.9785 806.534" | cs2cs -f %.9f EPSG:2949+5773 EPSG:4979
  # 47.607651808 -70.918224658 780.281923426
  ans <- tryCatch(first(reader() + set_crs(mtm7_egm96) + transform_crs(4979), f), error = function(e) e)
  if (inherits(ans, "error") && grepl("transformation|geoid grid", conditionMessage(ans))) skip("PROJ has no EGM96 geoid grid")
  expect_lt(max(abs(c(ans$X, ans$Y) - c(-70.918224658, 47.607651808))), 1e-7)
  expect_lt(abs(ans$Z - 780.281923426), 0.001)
})

test_that("transform_crs keeps the vertical CRS",
{
  # EPSG:9707 is WGS 84 + EGM96 height: Z is transformed but stays the same
  out1 <- tempfile(fileext = ".las")
  out2 <- tempfile(fileext = ".las")
  exec(reader() + set_crs(mtm7_egm96) + transform_crs(9707) + write_las(out1), on = f)
  exec(reader() + set_crs(mtm7_egm96) + transform_crs(32619) + write_las(out2), on = f)

  expect_match(read_crs(out1), "EGM96 height")
  expect_match(read_crs(out2), "UTM zone 19N.*EGM96 height")
  expect_equal(read_range(out1)[, "Z"], read_range(f)[, "Z"])
  expect_equal(read_range(out2)[, "Z"], read_range(f)[, "Z"])

  # Loaded in memory
  las <- read_cloud(out1)
  exec(transform_crs(32619), on = las)
  expect_match(exec(summarise(), on = las)$crs, "UTM zone 19N.*EGM96 height")

  # The error is the one of the file that cannot be reprojected
  expect_error(exec(reader() + transform_crs(9707) + summarise(), on = c(out1, f)), "describes the heights")
})

test_that("transform_crs reprojects each file from its own CRS",
{
  src <- read_range(f)

  # Back and forth: the file in degrees is reprojected from EPSG:4326, not from EPSG:2949
  ll <- tempfile(fileext = ".las")
  exec(reader() + transform_crs(4326) + write_las(ll), on = f)
  res <- exec(reader() + transform_crs(2949) + write_las(tempfile(fileext = "*.las")), on = c(f, ll))
  for (r in lapply(res, read_range)) expect_lt(max(abs(r - src)), 0.02)

  # Same CRS written with another WKT
  w <- tempfile(fileext = ".las")
  exec(reader() + set_crs(mtm7) + write_las(w), on = f)
  expect_false(identical(read_crs(f), read_crs(w)))
  res <- exec(reader() + transform_crs(32619) + write_las(tempfile(fileext = "*.las")), on = c(f, w))
  expect_equal(read_range(res[1]), read_range(res[2]))

  # The extent is the union of the reprojected files, 700 km apart
  skip_if_not_installed("terra")
  tif <- tempfile(fileext = ".tif")
  exec(reader() + transform_crs(4326) + rasterize(0.01, "count", ofile = tif), on = c(f, m))
  r <- terra::rast(tif)
  expect_equal(as.vector(terra::ext(r)), c(xmin = -78.65, xmax = -70.91, ymin = 45.28, ymax = 47.62))
  expect_equal(sum(terra::values(r), na.rm = TRUE), 73403 + 81590)
})

test_that("transform_crs fails when files in different CRS are read together",
{
  rel <- tempfile(fileext = ".las")
  exec(reader() + set_crs(32619) + write_las(rel), on = f) # same coordinates, another CRS
  exec(write_lax(), on = rel)

  # The buffer of triangulate() reads the other file, and so does a query
  expect_error(exec(reader() + transform_crs(4326) + triangulate() + summarise(), on = c(f, rel)), "different CRS")
  expect_error(exec(reader_circles(273500, 5274500, 20) + transform_crs(4326) + summarise(), on = c(f, rel)), "different CRS")
})

test_that("transform_crs gives the same coordinates with concurrent_files",
{
  # Each thread uses a copy of the transformations built on the main thread: PROJ may choose
  # another operation in another thread (e.g. a grid shift when terra or sf enabled the network)
  skip_if_not(has_omp_support())
  invisible(requireNamespace("terra", quietly = TRUE))

  strategy <- get_parallel_strategy()
  on.exit(if (is.null(strategy)) unset_parallel_strategy() else set_parallel_strategy(strategy), add = TRUE)

  td <- tempfile()
  dir.create(td)
  tiles <- exec(reader() + write_las(file.path(td, "tile_*.las")), on = m, chunk = 60)
  exec(write_lax(), on = tiles)

  run <- function(strategy)
  {
    set_parallel_strategy(strategy)
    res <- exec(reader() + transform_crs(32617) + write_las(tempfile(fileext = "*.las")), on = c(tiles, f))
    set_parallel_strategy(sequential())
    do.call(rbind, lapply(sort(res), function(x) exec(callback(function(d) d, expose = "xyzt", no_las_update = TRUE), on = x)))
  }

  ref <- run(sequential())
  expect_equal(nrow(ref), 81770 + 73403)
  expect_identical(run(concurrent_files(4)), ref)
})
