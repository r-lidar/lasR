test_that("voxel sampling works",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_voxel(5)
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_if_libcxx_shuffle() # because shuffle has different implementation and lead to slightly different valid outcomes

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

  skip_if_libcxx_shuffle() # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 27533L)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 7668, `2` = 15828, `3` = 3569, `4` = 451, `5` = 16, `6` = 1))
})


test_that("pixel sampling works",
 {
   f = system.file("extdata", "Topography.las", package="lasR")
   o = tempfile(fileext = ".las")
   vox = sampling_pixel(5)
   write = write_las(o)
   pipeline = vox + write + summarise()
   ans = exec(pipeline, on = f)

   skip_if_libcxx_shuffle() # because shuffle has different implementation and lead to slightly different valid outcomes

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

  skip_if_libcxx_shuffle() # because shuffle has different implementation and lead to slightly different valid outcomes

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


test_that("poisson sampling works",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  o = tempfile(fileext = ".las")
  vox = sampling_poisson(5)
  write = write_las(o)
  pipeline = vox + write + summarise()
  ans = exec(pipeline, on = f)

  skip_if_libcxx_shuffle() # because shuffle has different implementation and lead to slightly different valid outcomes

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

  skip_if_libcxx_shuffle() # because shuffle has different implementation and lead to slightly different valid outcomes

  expect_equal(ans$summary$npoints, 24281L)
  expect_equal(ans$summary$npoints_per_return, c(`1` = 4416, `2` = 15828, `3` = 3569, `4` = 451, `5` = 16, `6` = 1))
})


test_that("voxel and poisson sampling do not write outside the grid (#354)",
{
  # Negative coordinates with the max on the grid: the top points used to fall one cell outside
  # the grid and write past the end of the registry (segfault). All points are in distinct voxels.
  n = 2000
  las = data.frame(X = c(-n, rep(-1, n)), Y = c(-n, -(1:n)), Z = c(-2, rep(-1, n)))
  attr(las, "crs") = ""

  ans = exec(sampling_voxel(1) + summarise(), on = las)
  expect_equal(ans$npoints, n+1)

  ans = exec(sampling_poisson(1) + summarise(), on = las)
  expect_equal(ans$npoints, n+1)

  # A single point: (rmax - rmin)/res is 0.9999... on Y and Z and was truncated to 0, giving an
  # empty registry (segfault)
  p = data.frame(X = 0.12, Y = 0.47, Z = 1.23)
  attr(p, "crs") = ""

  ans = exec(sampling_voxel(0.1) + summarise(), on = p)
  expect_equal(ans$npoints, 1)

  ans = exec(sampling_poisson(0.1) + summarise(), on = p)
  expect_equal(ans$npoints, 1)
})

test_that("poisson sampling checks neighbour cells on large grids",
{
  # The extent is large enough to use the hash map registry instead of the vector registry.
  # The last two points are 1 apart in two different cells: only one of them must be retained.
  las = data.frame(X = c(0, 1000, 499, 500), Y = c(0, 1000, 500, 500), Z = c(0, 1000, 500, 500))
  attr(las, "crs") = ""

  ans = exec(sampling_poisson(2) + summarise(), on = las)
  expect_equal(ans$npoints, 3)
})

test_that("voxel sampling does not merge distinct voxels on large grids",
{
  # length = width = 65536 so length*width = 2^32: with 32-bit keys the last two points, stacked
  # in Z in two distinct voxels, had the same key and one of them was removed.
  M = 65533
  las = data.frame(X = c(0, M, 10, 10), Y = c(0, M, 10, 10), Z = c(0, 0, 0, 1))
  attr(las, "crs") = ""

  ans = exec(sampling_voxel(1) + summarise(), on = las)
  expect_equal(ans$npoints, 4)
})

test_that("pixel sampling works with a point on the edge of the grid (#354)",
{
  # The grid starts a few ulps above 0.3: the point was outside the grid
  p = data.frame(X = 0.3, Y = 0.3, Z = 1)
  attr(p, "crs") = ""

  expect_equal(exec(sampling_pixel(0.1) + summarise(), on = p)$npoints, 1)
  expect_equal(exec(sampling_pixel(0.1, method = "max") + summarise(), on = p)$npoints, 1)
  expect_equal(exec(sampling_pixel(0.1, method = "min") + summarise(), on = p)$npoints, 1)
})

test_that("sampling stages fail with an invalid resolution",
{
  f = system.file("extdata", "Topography.las", package="lasR")

  expect_error(exec(sampling_voxel(0), on = f), "res must be > 0")
  expect_error(exec(sampling_pixel(0), on = f), "res must be > 0")
  expect_error(exec(sampling_poisson(0), on = f), "distance must be > 0")
  expect_error(exec(sampling_pixel(0.001), on = f), "Too many cells")
})
