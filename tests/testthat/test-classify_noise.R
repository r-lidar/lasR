# ===== IVF ====

test_that("classify noise with ivf works",
{
  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_ivf(n = 50)
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 60721, `2` = 8053, `9` = 3835, `18` = 794))
})

test_that("classify noise with ivf works with non cubic voxels",
{
  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_ivf(res = c(5,5,10), n = 50)
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 61256, `2` = 8099, `9` = 3830, `18` = 218))

  expect_error(classify_with_ivf(res = c(5,5), n = 50), "res must be of length 3")
})

test_that("classify noise with ivf support filter",
{
  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_ivf(res = c(5,5,10), n = 50, filter = drop_class(9))
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 61229, `2` = 8059, `9` = 3897, `18` = 218))
})

test_that("classify noise with ivf keeps the points on the faces of the bounding box in the grid #354",
{
  get_class = function(data) data$Classification

  # The grid spans [0.2, 0.5[ in X and (0.5 - 0.2)/0.1 is 2.9999999999999996: the count was truncated to
  # 2 voxels, so the isolated first point, in the last column, read the count of the voxel of the second
  # point, which is a neighbour of the third one, and was not classified.
  las = data.frame(X = c(0.45, 0.25, 0.25), Y = c(0.05, 0.15, 0.05), Z = 0.05, Classification = 1L)
  ans = exec(classify_with_ivf(0.1, n = 1) + callback(get_class, expose = "c", no_las_update = TRUE), on = las)
  expect_equal(ans, c(18L, 1L, 1L))

  # One point per voxel, no isolated point: the registry was read past its end on the top layer
  v = c(0.25, 0.35, 0.45)
  las = expand.grid(X = v, Y = v, Z = v)
  las$Classification = 1L
  ans = exec(classify_with_ivf(0.1, n = 1) + callback(get_class, expose = "c", no_las_update = TRUE), on = las)
  expect_true(all(ans == 1L))

  # The last point is in the voxel above the other two, also below 0 where the rounded upper bound of the
  # grid is -1: no point is isolated
  for (dx in c(0, 3, -10, 10))
  {
    las = data.frame(X = c(-1.75, -1.25, -1) + dx, Y = 0, Z = 0, Classification = 1L)
    ans = exec(classify_with_ivf(1, n = 1) + callback(get_class, expose = "c", no_las_update = TRUE), on = las)
    expect_equal(ans, c(1L, 1L, 1L))
  }
})

test_that("classify noise with ivf requires a resolution > 0",
{
  f = system.file("extdata", "Example.las", package="lasR")
  expect_error(exec(classify_with_ivf(0), on = f), "res must be > 0")
  expect_error(exec(classify_with_ivf(c(1, 1, 0)), on = f), "res must be > 0")
})

test_that("classify noise with ivf fails with more than INT_MAX voxels on an axis",
{
  f = system.file("extdata", "Example.las", package="lasR")
  expect_error(exec(classify_with_ivf(1e-12), on = f), "'ivf'.*res is too small for the extent")
})



test_that("classify noise with ivf works using unorder map",
{
  skip("Not testable with new API")

  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_ivf(n = 50)
  ans = exec(class+summarise(), f)
  class$classify_with_ivf$force_map = TRUE

  expect_equal(ans$npoints_per_class, c(`1` = 60721, `2` = 8053, `9` = 3835, `18` = 794))
})

#  ===== SOR =====

test_that("classify noise with sor works",
{
  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_sor(m = 3)
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 60563, `2` = 8076, `9` = 3877, `18` = 887))
  expect_equal(sum(ans$npoints_per_class), 73403L)

  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_sor(k = 5, m = 6)
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 61301, `2` = 8158, `9` = 3896, `18` = 48))
  expect_equal(sum(ans$npoints_per_class), 73403L)
})

test_that("classify noise with sor fails if k < 2",
{
  expect_error(classify_with_sor(k = 1), "less than 2-nearest neighbors")
})

# ===== IPF ====

test_that("classify noise with ipf works",
{
  f <- system.file("extdata", "Topography.las", package="lasR")
  class = classify_with_ipf(r = 4, n = 0L)
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 60267, `2` = 7954, `9` = 3889, `18` = 1293))

  class = classify_with_ipf(r = 4, n = 1L)
  ans = exec(class+summarise(), f)

  expect_equal(ans$npoints_per_class, c(`1` = 56907, `2` = 7365, `9` = 3860, `18` = 5271))
})


test_that("classify noise with ipf fails if r < 0",
{
  expect_error(classify_with_ipf(r = -1), "radius must be positive")
})


