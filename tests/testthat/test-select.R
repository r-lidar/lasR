test_that("select with grid works",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  pipeline = filter_with_grid(10, "max") + summarise()
  ans = exec(pipeline, on = f)

  expect_equal(ans$npoints, 848)
  expect_equal(as.numeric(names(ans$z_histogram[11])), c(816))
  expect_equal(unname(ans$z_histogram[11]), c(112))

  pipeline = filter_with_grid(5, "min") + summarise()
  ans = exec(pipeline, on = f)

  expect_equal(ans$npoints, 3042)
  expect_equal(as.numeric(names(ans$z_histogram[11])), c(808))
  expect_equal(unname(ans$z_histogram[11]), c(406))

  pipeline = filter_with_grid(10, "max", keep_ground()) + summarise()
  ans = exec(pipeline, on = f)

  expect_equal(ans$npoints, 789)
  expect_equal(as.numeric(names(ans$z_histogram[11])), c(808))
  expect_equal(unname(ans$z_histogram[11]), c(148))

})

test_that("select with grid keeps the points on the edges of the bounding box in the grid",
{
  # 0.3 rounded on the 0.1 grid is a few ulps above 0.3: the first two points were out of the grid
  # (cell -1) and were registered before the start of the registry (crash or heap corruption)
  las = data.frame(X = c(0.3, 0.35, 0.45, 0.55), Y = c(0.35, 0.3, 0.45, 0.55), Z = c(1, 2, 3, 4))
  get_z = function(data) sort(data$Z)

  ans = exec(filter_with_grid(0.1, "max") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(2, 3, 4))
  ans = exec(filter_with_grid(0.1, "min") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(1, 3, 4))

  # Negative coordinates: the upper bound of the grid is a few ulps below -0.2, the last point was out
  # of the grid. It is on the upper edge of the grid, which belongs to the last cell.
  las = data.frame(X = c(-0.45, -0.35, -0.25, -0.2), Y = c(-0.45, -0.35, -0.25, -0.2), Z = c(1, 2, 3, 4))
  ans = exec(filter_with_grid(0.1, "max") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(1, 2, 4))
  ans = exec(filter_with_grid(0.1, "min") + callback(get_z, expose = "z", no_las_update = TRUE), on = las)
  expect_equal(ans, c(1, 2, 3))
})

test_that("select with grid requires a resolution > 0",
{
  f = system.file("extdata", "Example.las", package="lasR")
  expect_error(exec(filter_with_grid(0), on = f), "res must be > 0")
})

test_that("select with grid fails on a grid with more than INT_MAX cells",
{
  # 65549 x 65549 cells: the number of cells wrapped around to 1704105 (crash)
  las = expand.grid(X = seq(0, 1000, 50), Y = seq(0, 1000, 50))
  las$Z = 1
  expect_error(exec(filter_with_grid(0.015256, "max"), on = las), "'grid filter'.*res is too small for the extent")
})
