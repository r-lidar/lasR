test_that("buffer tiles",
{
  f <- system.file("extdata", "bcts/", package="lasR")

  read = reader_las()
  write = write_las(paste0(tempdir(), "/*_buffered.las"), keep_buffer = TRUE)
  ans = exec(read+write, on = f, buffer = 25)

  cont1 = exec(reader_las() + hulls(), on = f)
  cont2 = exec(reader_las() + hulls(), on = ans)

  expect_equal(dim(cont1), c(4L,1L))

  area = function(m) { diff(m[1:2,1]) * diff(m[2:3,2])}
  area1 = as.numeric(sum(sf::st_area(cont1)))
  area2 = as.numeric(sum(sf::st_area(cont2)))

  expect_equal(area1, 206788.110)
  expect_equal(area2, 236802.182)
})

test_that("normalize & dtm",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  pipeline = reader_las() + dtm() + normalize() + summarise() + chm(2)
  suppressWarnings(ans <- exec(pipeline, on = f))

  expect_length(ans, 3L)
  expect_s4_class(ans[[1]], "SpatRaster")

  x = as.numeric(names(ans$summary$z_histogram))
  w = ans$summary$z_histogram

  expect_equal(mean(x*w/sum(w)), 0.23, tolerance = 0.01)

  pipeline = reader_las() + dtm(add_class = 9) + hag() + summarise() + chm(1, TRUE)
  suppressWarnings(ans <- exec(pipeline, on = f))

  expect_length(ans, 3L)
  expect_s4_class(ans[[1]], "SpatRaster")

  x = as.numeric(names(ans$summary$z_histogram))
  w = ans$summary$z_histogram

  # was not actually normalized because put in extrabyte
  expect_equal(mean(x*w/sum(w)), 38.47, tolerance = 0.01)
})

test_that("pipleline info works",
{
  f <- system.file("extdata", "bcts/", package="lasR")

  pipeline = triangulate() + rasterize(1)
  info = lasR:::get_pipeline_info(pipeline)

  expect_equal(info$streamable, FALSE)
  expect_equal(info$buffer, 20)
  expect_equal(info$read_points, TRUE)

  pipeline = hulls()
  info = lasR:::get_pipeline_info(pipeline)

  expect_equal(info$streamable, TRUE)
  expect_equal(info$buffer, 0)
  expect_equal(info$read_points, FALSE)

  pipeline = rasterize(10)
  info = lasR:::get_pipeline_info(pipeline)

  expect_equal(info$streamable, TRUE)
  expect_equal(info$buffer, 0)
  expect_equal(info$read_points, TRUE)

  pipeline = .APIOPERATIONS$make_stage("plop", list(a = 1))
  expect_error(lasR:::get_pipeline_info(pipeline), "Unsupported stage: plop")
})

test_that("processor does not fails without reader",
{
  f <- system.file("extdata", "bcts/", package="lasR")

  expect_error(exec(local_maximum(10) + reader_las(), on = f),  "not preceded by a reader stage")
  expect_error(exec(hulls() + reader_las(), on = f),  "A 'reader' stage is missing or is at an incorrect position in the pipeline")
})

test_that("independent_files processes overlapping files separately",
{
  points <- expand.grid(X = c(0, 1, 2), Y = c(0, 1, 2))
  files <- file.path(tempdir(), c("survey_2023.las", "survey_2024.las"))
  for (i in 1:2)
  {
    points$Z <- 100 * i
    exec(set_crs(32617) + write_las(files[i]), points)
  }

  pipeline <- summarise(metrics = c("count", "z_mean"))
  ans <- exec(pipeline, files)
  expect_equal(ans$npoints, 36)

  ans <- exec(pipeline, files, independent_files = TRUE)
  expect_equal(ans$npoints, 18)
  expect_equal(ans$metrics$count, c(9, 9))
  expect_equal(ans$metrics$z_mean, c(100, 200))

  out <- exec(write_las(file.path(tempdir(), "*_indep.las")), files, independent_files = TRUE)
  expect_equal(sapply(out, function(f) exec(summarise(), f)$npoints), c(9, 9), ignore_attr = TRUE)

  # triangulate() requests a buffer that independent_files must override
  out <- exec(triangulate() + write_las(file.path(tempdir(), "*_tri.las")), files, independent_files = TRUE)
  expect_equal(sapply(out, function(f) exec(summarise(), f)$npoints), c(9, 9), ignore_attr = TRUE)

  expect_error(exec(summarise(), files, independent_files = TRUE, buffer = 10), "independent_files requires buffer = 0")
  expect_error(exec(reader_circles(1, 1, 1) + summarise(), files, independent_files = TRUE), "cannot be combined with spatial-query readers")

  # Where files overlap, the raster of the last file overwrites the previous ones.
  # The global strategy set in setup.R has precedence over 'ncores': unset it to process
  # the files sequentially, in order, so the second file is always written last
  strategy <- get_parallel_strategy()
  unset_parallel_strategy()
  on.exit(set_parallel_strategy(strategy))

  pipeline <- rasterize(1, "z_mean")

  # Each job reads the points of both files: mean of 100 and 200
  ans <- exec(pipeline, files, ncores = sequential())
  expect_equal(unique(na.omit(as.numeric(terra::values(ans)))), 150)

  # Each job reads only its own file: the second one overwrites the first one
  ans <- exec(pipeline, files, ncores = sequential(), independent_files = TRUE)
  expect_equal(unique(na.omit(as.numeric(terra::values(ans)))), 200)
})
