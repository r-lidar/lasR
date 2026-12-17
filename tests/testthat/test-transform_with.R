test_that("tw can normalize",
{
  f <- system.file("extdata", "Topography.las", package="lasR")
  mesh  = triangulate(50)
  norm = mesh + transform_with(mesh)
  pipeline = reader_las(filter = "-keep_class 2") + norm + write_las()
  g = exec(pipeline, on = f)

  pipeline = reader_las(filter = "-keep_class 2") + summarise()
  u = exec(pipeline, on = g)

  expect_equal(as.numeric(names(u$z_histogram)), c(0))
  expect_equal(unname(u$z_histogram), c(8159))
})

test_that("tw can normalize with extrabyte and sets scale and offsets",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  mesh  = triangulate(50, filter = keep_ground())
  exby = add_extrabytes("int", "HAG", "Height Above Ground")
  norm = transform_with(mesh, store_in_attribute = "HAG")
  pipeline = reader_las() + mesh + exby + norm + write_las()
  suppressWarnings(g <- exec(pipeline, on = f))

  pipeline = reader_las() + callback(function(data) { return(data$HAG) }, expose = "0")
  u = exec(pipeline, on = g)
  expect_equal(range(u), c(-2.476, 20.977), tolerance = 0.0005)
})

test_that("tw can normalize with a raster",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  mesh  = triangulate(0, filter = keep_ground())
  dtm = rasterize(1, mesh, ofile = "")
  norm = transform_with(dtm)
  pipeline = reader_las() + mesh + dtm + norm + write_las()
  suppressWarnings(g <- exec(pipeline, on = f))

  pipeline = reader_las(filter = keep_ground()) + callback(function(data) { return(data$Z) }, expose = "z")
  u = exec(pipeline, on = g)
  expect_equal(mean(u), 0, tolerance = 0.01)
  expect_equal(sd(u), 0.075, tolerance = 0.003)
})

test_that("tw can normalize with extrabyte",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  olas = templas()
  pipeline <- reader_las() + hag() + write_las(olas)
  ans = exec(pipeline, on = f) |> suppressWarnings()

  del = triangulate(use_attribute = "HAG")
  dtm = rasterize(2, del)
  pipeline <- reader_las(filter = keep_ground()) + del + dtm
  ans = exec(pipeline, on = olas)

  expect_true(all(as.numeric(na.omit(as.numeric(ans[]))) == 0))

  #del = triangulate(use_attribute = "PP")
  #dtm = rasterize(2, del)
  #pipeline <- reader_las(filter = keep_ground()) + del + dtm
  #expect_error(exec(pipeline, on = olas), "no extrabyte attribute 'PP' found")
})

test_that("tw can translate with a matrix ",
{
  m = matrix(c(1,0,0,-500000,
               0,1,0,-500000,
               0,0,1,150,
               0,0,0,1), 4, 4, byrow = TRUE)

  f <- system.file("extdata", "Megaplot.las", package="lasR")

  olas = templas()
  pipeline <- reader_las() + transform_with(m) + summarise() + write_las(olas)
  ans = exec(pipeline, on = f)

  expect_equal(ans$summary$npoints, 81590)
})

test_that("tw can rotate with a matrix ",
{
  a = pi/4
  m = matrix(c(cos(a),-sin(a),0,0,
               sin(a),cos(a),0,0,
               0,0,1,100,
               0,0,0,1), 4, 4, byrow = TRUE)

  f <- system.file("extdata", "Megaplot.las", package="lasR")

  olas = templas()
  pipeline <- reader_las() + transform_with(m) + summarise() + write_las(olas)
  ans = exec(pipeline, on = f)

  las = read_las(ans$write_las)
  xrange = range(las$X)
  yrange = range(las$Y)
  zrange = range(las$Z)

  expect_equal(ans$summary$npoints, 81590)
  expect_equal(xrange, c(-3064063.75, -3063738.72))
  expect_equal(yrange, c(4032305.31, 4032629.32))
  expect_equal(zrange, c(100.00, 129.97))
})

test_that("tw with operator '=' stores raster value as-is into a per-point attribute",
{
  f = system.file("extdata", "MixedConifer.las", package="lasR")

  reader = reader_las(filter = "-keep_first")
  chm = rasterize(1, "max")
  lmx = local_maximum(5)
  tree = region_growing(chm, lmx, max_cr = 10)
  exby = add_extrabytes("int", "MYTID", "tree segmentation ID")
  # Use nearest-neighbor sampling so the integer label is preserved exactly.
  set  = transform_with(tree, operator = "=", store_in_attribute = "MYTID", bilinear = FALSE)

  olas = templas()
  pipeline = reader + chm + lmx + tree + exby + set + write_las(olas)
  ans = exec(pipeline, on = f)

  read = reader_las() + callback(function(data) { return(data$MYTID) }, expose = "E")
  ids  = exec(read, on = ans$write_las)

  expect_true(any(ids > 0))                  # at least some points were labelled
  expect_true(any(ids == 0))                 # unsegmented points kept their default 0 (not deleted)

  # With nearest-neighbor sampling the per-point IDs must be a subset of the raster IDs.
  raster_ids = sort(unique(na.omit(as.numeric(ans$region_growing[]))))
  point_ids  = sort(unique(ids[ids > 0]))
  expect_true(all(point_ids %in% raster_ids))
})

test_that("tw operator '=' requires store_in_attribute",
{
  f = system.file("extdata", "Topography.las", package="lasR")

  mesh = triangulate(50, filter = keep_ground())
  dtm  = rasterize(1, mesh, ofile = "")
  bad  = transform_with(dtm, operator = "=")
  pipeline = reader_las() + mesh + dtm + bad

  expect_error(exec(pipeline, on = f), "store_in_attribute")
})

test_that("tw rejects an unsupported operator",
{
  f = system.file("extdata", "Topography.las", package="lasR")

  mesh = triangulate(50, filter = keep_ground())
  dtm  = rasterize(1, mesh, ofile = "")
  bad  = transform_with(dtm, operator = "*")
  pipeline = reader_las() + mesh + dtm + bad

  expect_error(exec(pipeline, on = f), "invalid operator")
})

test_that("tw fails with non orthogonal matrix",
{
  f <- system.file("extdata", "Example.las", package="lasR")

  m = matrix(c(8,0,0,-500000,
               0,1,0,-500000,
               0,0,1,150,
               0,0,0,1), 4, 4, byrow = TRUE)

  pipeline <- transform_with(m)
  expect_error(exec(pipeline, on = f), "the matrix is not orthogonal")

  m = matrix(c(1,0,1,-500000,
               0,1,0,-500000,
               0,0,1,150,
               0,0,0,1), 4, 4, byrow = TRUE)

  pipeline <- transform_with(m)
  expect_error(exec(pipeline, on = f), "the matrix is not orthogonal")
})

# Extrapolation outside the triangulation (#270)
#
# Ground: a 5 x 5 grid with 10 m spacing on a slope Z = 0.25 + X/10. Points not covered by the
# triangulation must get the Z of the nearest ground point and must not be discarded.

ground_grid = function()
{
  g = expand.grid(X = seq(0, 40, 10), Y = seq(0, 40, 10))
  g$Z = 0.25 + g$X / 10
  g$Classification = 2L
  g
}

vegetation = function(X, Y, Z) data.frame(X = X, Y = Y, Z = Z, Classification = 1L)

get_data = callback(function(data) data, expose = "xyzcE", no_las_update = TRUE)

test_that("hag() does not discard points outside the hull of the ground points (#270)",
{
  f = system.file("extdata", "Topography.las", package="lasR")
  ans = exec(hag() + summarise(), on = f) |> suppressWarnings()
  expect_equal(ans$npoints, 73403)
})

test_that("tw with a triangulation extrapolates with the nearest ground point (#270)",
{
  veg = vegetation(X = c(15,  45, -3), Y = c(15, 21, 2), Z = c(10, 10, 5))
  las = rbind(ground_grid(), veg)

  ans = exec(hag() + get_data, on = las)
  hag = ans$HAG[ans$Classification == 1]

  expect_equal(nrow(ans), nrow(las))
  expect_equal(hag[1], 10 - 1.75, tolerance = 1e-3) # inside: interpolated
  expect_equal(hag[2], 10 - 4.25, tolerance = 1e-3) # outside: nearest ground is (40, 20, 4.25)
  expect_equal(hag[3],  5 - 0.25, tolerance = 1e-3) # outside: nearest ground is (0, 0, 0.25)
})

test_that("tw with max_edge keeps the holes but extrapolates outside the hull (#270)",
{
  # Remove the ground point (20, 20) to create a hole larger than max_edge
  ground = ground_grid()
  ground = ground[!(ground$X == 20 & ground$Y == 20), ]
  veg = vegetation(X = c(19, 45), Y = c(21, 21), Z = c(10, 10))
  las = rbind(ground, veg)

  mesh = triangulate(15, filter = keep_ground())
  norm = transform_with(mesh, store_in_attribute = "HAG")
  exby = add_extrabytes("double", "HAG", "Height Above Ground")
  ans = exec(mesh + exby + norm + get_data, on = las)
  veg = ans[ans$Classification == 1, ]

  expect_equal(nrow(veg), 1)        # the point in the hole is discarded
  expect_equal(veg$X, 45)           # the point outside the hull is kept...
  expect_equal(veg$HAG, 10 - 4.25)  # ...with the nearest ground point (40, 20, 4.25)
})

test_that("tw with a raster extrapolates nodata with the nearest valid cell (#270)",
{
  veg = vegetation(X = c(15, 45), Y = c(15, 21), Z = c(10, 10))
  las = rbind(ground_grid(), veg)

  mesh = triangulate(filter = keep_ground())
  dtm  = rasterize(1, mesh, ofile = "")
  norm = transform_with(dtm, store_in_attribute = "HAG", bilinear = FALSE)
  exby = add_extrabytes("double", "HAG", "Height Above Ground")
  ans = exec(mesh + dtm + exby + norm + get_data, on = las)
  hag = ans$HAG[ans$Classification == 1]

  expect_equal(nrow(ans), nrow(las))
  expect_equal(hag[1], 10 - 1.80, tolerance = 0.01) # inside: cell centred on (15.5, 15.5)
  expect_equal(hag[2], 10 - 4.20, tolerance = 0.01) # outside: nearest valid cell centred on (39.5, y)
})
