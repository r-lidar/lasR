test_that("voxel sampling works",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_voxel(5)
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_on_os("mac") # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 7864L)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 5912, `2` = 1496, `3` = 394, `4` = 57, `5` = 4, `6` = 1))
})

test_that("voxel sampling respect filter",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_voxel(5, filter = keep_first())
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_on_os("mac") # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 27533L)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 7668, `2` = 15828, `3` = 3569, `4` = 451, `5` = 16, `6` = 1))
})

test_that("voxel sampling keeps the points on the faces of the bounding box in the grid #354",
{
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)

  # One point per voxel. (0.5 - 0.2)/0.1 = 2.9999999999999996 was truncated to 2 voxels
  v = c(0.25, 0.35, 0.45)
  las = expand.grid(X = v, Y = v, Z = v)
  ans = exec(sampling_voxel(0.1) + count, on = las)
  expect_equal(ans, nrow(unique(floor(round(las*100)/10))))
  expect_equal(ans, 27L)

  # 0.3 rounded on the 0.1 grid is a few ulps above 0.3: voxel -1
  las = data.frame(X = c(0.3, 0.35, 0.45), Y = c(0.3, 0.35, 0.45), Z = c(0.3, 0.35, 0.45))
  ans = exec(sampling_voxel(0.1) + count, on = las)
  expect_equal(ans, nrow(unique(floor(round(las*100)/10))))
  expect_equal(ans, 2L)
})

test_that("voxel sampling does not merge distinct voxels on large extents",
{
  # 22000 x 22000 x 10 voxels. The 32-bit keys of the last two points were equal (66005000)
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)
  las = data.frame(X = c(0.05, 2199.95, 500.05, 29.65), Y = c(0.05, 2199.95, 300.05, 22.65), Z = c(0.05, 0.95, 0.05, 0.95))
  ans = exec(sampling_voxel(0.1) + count, on = las)
  expect_equal(ans, nrow(unique(floor(round(las*100)/10))))
  expect_equal(ans, 4L)
})


test_that("pixel sampling works",
 {
   f = system.file("extdata", "Topography.las", package="lasR")
   o = tempfile(fileext = ".las")
   vox = sampling_pixel(5)
   write = write_las(o)
   pipeline = vox + write + summarise()
   ans = exec(pipeline, on = f)

   skip_on_os("mac") # because shuffle has different implementation and lead to slightly different valid outcomes

   expect_equal(ans$summary$npoints, 3042L)
   expect_equal(ans$summary$npoints_per_return, c(`1` = 2352, `2` = 547, `3` = 128, `4` = 14, `6` = 1))
})

test_that("pixel sampling respect filter",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_pixel(5, filter = keep_first())
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_on_os("mac") # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 22907)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 3042, `2` = 15828, `3` = 3569, `4` = 451, `5` = 16, `6` = 1))
})

test_that("pixel sampling using max intensity",
{
  f = system.file("extdata", "Topography.las", package="lasR")

  vox = sampling_pixel(50, method = "max", use_attribute = "Intensity")
  pipeline = vox + summarise()
  ans = exec(pipeline, on = f)

  expect_equal(ans$npoints, 36L)
  expect_equal(unname(ans$i_histogram[2]), c(17))
  expect_equal(unname(ans$i_histogram[20]), c(1))

  f = system.file("extdata", "Topography.las", package="lasR")
  vox = sampling_pixel(50, method = "min", use_attribute = "Intensity")
  pipeline = vox + summarise()
  ans = exec(pipeline, on = f)

  expect_equal(ans$npoints, 36L)

  expect_error(sampling_pixel(50, method = "plop", use_attribute = "Intensity"))
})

test_that("pixel sampling keeps the points on the edges of the bounding box in the grid",
{
  # 0.3 rounded on the 0.1 grid is a few ulps above 0.3: cell -1
  las = data.frame(X = c(0.3, 0.35, 0.45, 0.55), Y = c(0.35, 0.3, 0.45, 0.55), Z = c(1, 2, 3, 4))
  expect_equal(nrow(unique(floor(round(las[, 1:2]*100)/10))), 3L)

  get_z = function(data) sort(data$Z)
  ans = exec(sampling_pixel(0.1) + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_length(ans, 3L)
  ans = exec(sampling_pixel(0.1, method = "max") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(2, 3, 4))
  ans = exec(sampling_pixel(0.1, method = "min") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(1, 3, 4))

  # The upper bound of the grid is a few ulps below -0.2: cell -1
  las = data.frame(X = c(-0.45, -0.35, -0.25, -0.2), Y = c(-0.45, -0.35, -0.25, -0.2), Z = c(1, 2, 3, 4))
  ans = exec(sampling_pixel(0.1) + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_length(ans, 3L)
  ans = exec(sampling_pixel(0.1, method = "max") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(1, 2, 4))
  ans = exec(sampling_pixel(0.1, method = "min") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(1, 2, 3))
})

test_that("pixel sampling works on a grid with more than INT_MAX cells",
{
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)

  # 50002 x 50002 cells
  las = data.frame(X = c(0, 1000, 0, 1000, 1000), Y = c(0, 0, 1000, 1000, 1000), Z = c(1, 2, 3, 4, 5))
  expect_equal(exec(sampling_pixel(0.02) + count, on = las), 4L)

  # 85000 x 85000 cells. The 32-bit cells of the last two points were equal (85020000)
  las = data.frame(X = c(0.005, 849.995, 200.005, 222.965), Y = c(0.005, 849.995, 839.995, 334.705), Z = c(1, 2, 3, 4))
  expect_equal(exec(sampling_pixel(0.01) + count, on = las), 4L)

  # 100002 x 100002 cells
  las = expand.grid(X = seq(0, 1000, 50), Y = seq(0, 1000, 50))
  las$Z = 1
  expect_equal(exec(sampling_pixel(0.01) + count, on = las), 441L)

  # min and max allocate one element per cell, random fails above INT_MAX columns
  expect_error(exec(sampling_pixel(0.01, method = "max"), on = las), "Too many cells")
  expect_error(exec(sampling_pixel(1e-7), on = las), "Too many cells")
})


test_that("poisson sampling works",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_poisson(5)
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_on_os("mac") # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 4669L)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 3596, `2` = 785, `3` = 238, `4` = 48, `5` = 1, `6` = 1))
})

test_that("poisson sampling respect filter",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_poisson(5, filter = keep_first())
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_on_os("mac") # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 24281L)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 4416, `2` = 15828, `3` = 3569, `4` = 451, `5` = 16, `6` = 1))
})

test_that("poisson sampling keeps the points on the faces of the bounding box in the grid #354",
{
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)

  # Same bounding boxes as in the voxel sampling test
  v = c(0.25, 0.45)
  las = expand.grid(X = v, Y = v, Z = v)
  ans = exec(sampling_poisson(0.1) + count, on = las)
  expect_equal(ans, 8L) # the points are 0.2 apart

  las = data.frame(X = c(0.3, 0.35, 0.45), Y = c(0.3, 0.35, 0.45), Z = c(0.3, 0.35, 0.45))
  ans = exec(sampling_poisson(0.1) + count, on = las)
  expect_equal(ans, 2L) # the first two points are 0.087 apart, the third is 0.17 away
})

test_that("poisson sampling checks the neighbour voxels on large extents",
{
  # 1000 x 1000 x 100 voxels: hash map. The last two points are 0.2 apart in adjacent voxels
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)
  las = data.frame(X = c(0.5, 999.5, 500.9, 501.1), Y = c(0.5, 999.5, 500.5, 500.5), Z = c(0.5, 99.5, 50.5, 50.5))
  ans = exec(sampling_poisson(1) + count, on = las)
  expect_equal(ans, 3L)

  # 100 x 100 x 10 voxels: vector
  las = data.frame(X = c(0.5, 99.5, 50.9, 51.1), Y = c(0.5, 99.5, 50.5, 50.5), Z = c(0.5, 9.5, 5.5, 5.5))
  ans = exec(sampling_poisson(1) + count, on = las)
  expect_equal(ans, 3L)
})

test_that("voxel and poisson sampling work on a single point or a flat chunk #354",
{
  # A single layer of voxels could be truncated to 0 voxels
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)
  one = data.frame(X = 0.12, Y = 0.47, Z = 1.23)
  identical = data.frame(X = rep(0.12, 5), Y = rep(0.47, 5), Z = rep(1.23, 5))
  negative = data.frame(X = -0.12, Y = -0.47, Z = -1.23)
  ongrid = data.frame(X = 0.3, Y = 0.3, Z = 0.3)
  flat = data.frame(X = c(0.12, 0.47, 0.83), Y = c(0.12, 0.47, 0.83), Z = 1.23)

  for (stage in list(sampling_voxel(0.1), sampling_poisson(0.1)))
  {
    expect_equal(exec(stage + count, on = one), 1L)
    expect_equal(exec(stage + count, on = identical), 1L)
    expect_equal(exec(stage + count, on = negative), 1L)
    expect_equal(exec(stage + count, on = ongrid), 1L)
    expect_equal(exec(stage + count, on = flat), 3L)
  }
})

test_that("voxel sampling does not depend on the sign of the coordinates",
{
  # The last point is on the face of two voxels. Below 0 the rounded upper bound is -1 and the top point
  # needs one more voxel.
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)
  for (dx in c(0, 3, -10, 10))
  {
    las = data.frame(X = c(-1.75, -1.25, -1) + dx, Y = 0, Z = 0)
    expect_equal(exec(sampling_voxel(1) + count, on = las), 2L)
  }
})

test_that("sampling stages require a resolution > 0",
{
  f = system.file("extdata", "Example.las", package="lasR")
  expect_error(exec(sampling_voxel(0), on = f), "res must be > 0")
  expect_error(exec(sampling_voxel(-1), on = f), "res must be > 0")
  expect_error(exec(sampling_poisson(0), on = f), "distance must be > 0")
  expect_error(exec(sampling_pixel(0), on = f), "res must be > 0")
})

test_that("voxel sampling fails and poisson sampling works with more than INT_MAX voxels on an axis",
{
  # sampling_poisson clamps the counts: far voxels are merged
  f = system.file("extdata", "Example.las", package="lasR")
  count = callback(function(data) nrow(data), expose = "x", no_las_update = TRUE)
  expect_error(exec(sampling_voxel(1e-12), on = f), "Too many voxels")
  expect_equal(exec(sampling_poisson(1e-12) + count, on = f), 30L)

  # Duplicated points in the clamped voxels
  las = data.frame(X = c(0, 0, 1000, 1000), Y = c(0, 0, 1000, 1000), Z = c(0, 0, 100, 100))
  expect_equal(exec(sampling_poisson(1e-12) + count, on = las), 2L)

  # 1e7 x 1e7 x 1e6 voxels
  las = data.frame(X = c(0, 0, 1000, 1000), Y = c(0, 0, 1000, 1000), Z = c(0, 0, 100, 100))
  expect_equal(exec(sampling_voxel(1e-4) + count, on = las), 2L)
})

