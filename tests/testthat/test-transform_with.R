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

# Independent IDW of the k nearest points (2D) within rmax. Returns NA when no point is within rmax and
# NaN when the k-th and (k+1)-th nearest points are at the same distance (the choice is then arbitrary).
idw = function(x, y, gx, gy, gz, k = 3, p = 1, rmax = 50)
{
  d = sqrt((gx - x)^2 + (gy - y)^2)
  o = order(d)
  if (length(d) > k && d[o[k]] == d[o[k+1]]) return(NaN)
  o = o[seq_len(min(k, length(d)))]
  o = o[d[o] <= rmax]
  if (length(o) == 0) return(NA_real_)
  if (d[o[1]] == 0) return(gz[o[1]])
  w = 1/d[o]^p
  sum(w*gz[o])/sum(w)
}

test_that("tw extrapolate keeps the points outside the triangulation in hag() and normalize() (#270)",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  n = function(pipeline) exec(reader_las() + pipeline + summarise(), on = f)$npoints

  expect_equal(n(hag()), 73243)
  expect_equal(n(normalize()), 73243)
  expect_equal(n(hag(extrapolate = TRUE)), 73403)
  expect_equal(n(normalize(extrapolate = TRUE)), 73403)
  expect_equal(n(hag(extrapolate = TRUE, rmax = Inf)), 73403)
})

test_that("tw extrapolate does not change the points covered by the triangulation and extrapolates the others with an IDW (#270)",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  # With operator '=' the points not covered keep the initial value -1. Ground Z is ~800 m.
  tri   = triangulate(filter = keep_ground())
  eb    = add_extrabytes("double", "tin", "") + add_extrabytes("double", "ext", "") + add_extrabytes("double", "ext2", "")
  init  = edit_attribute(attribute = "tin", value = -1) + edit_attribute(attribute = "ext", value = -1) + edit_attribute(attribute = "ext2", value = -1)
  tin   = transform_with(tri, operator = "=", store_in_attribute = "tin")
  ext   = transform_with(tri, operator = "=", store_in_attribute = "ext", extrapolate = TRUE)
  ext2  = transform_with(tri, operator = "=", store_in_attribute = "ext2", extrapolate = TRUE, rmax = 2)
  read  = callback(function(data) data, expose = "xyzcE", no_las_update = TRUE)

  # Sequential: in parallel, a point on an edge shared by two triangles gets the value of either
  # triangle in interpolate(), which may differ by a tiny amount between 'tin' and 'ext'. The global
  # strategy has precedence on the argument 'ncores' of exec(), so it is set for this test.
  strategy = get_parallel_strategy()
  on.exit(if (is.null(strategy)) unset_parallel_strategy() else set_parallel_strategy(strategy), add = TRUE)
  set_parallel_strategy(sequential())
  las   = exec(reader_las() + tri + eb + init + tin + ext + ext2 + read, on = f)

  expect_equal(nrow(las), 73403)

  covered = las$tin != -1
  expect_equal(sum(!covered), 160)

  # Covered points: same value with and without extrapolation
  expect_identical(las$ext[covered], las$tin[covered])
  expect_identical(las$ext2[covered], las$tin[covered])

  # Not covered: IDW of the 3 nearest ground points
  g = las[las$Classification == 2,]
  u = las[!covered,]
  expected = mapply(idw, u$X, u$Y, MoreArgs = list(gx = g$X, gy = g$Y, gz = g$Z))
  ok = !is.nan(expected)
  expect_gt(sum(ok), 150)
  expect_equal(u$ext[ok], expected[ok], tolerance = 1e-8)

  # With rmax = 2 the points without ground point within 2 m are not extrapolated (left at -1 with '=')
  expected = mapply(idw, u$X, u$Y, MoreArgs = list(gx = g$X, gy = g$Y, gz = g$Z, rmax = 2))
  out = is.na(expected) & !is.nan(expected)
  expect_true(any(out))
  expect_true(any(!out))
  expect_true(all(u$ext2[out] == -1))
  ok = !is.na(expected)
  expect_equal(u$ext2[ok], expected[ok], tolerance = 1e-8)

  # The same points are removed with operator '-'
  norm = transform_with(tri, extrapolate = TRUE, rmax = 2)
  ans = exec(reader_las() + tri + norm + summarise(), on = f)
  expect_equal(ans$npoints, 73403 - sum(out))
})

test_that("tw extrapolate fills the triangles discarded by max_edge (#270)",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  mesh = triangulate(max_edge = 20, filter = keep_ground())

  ans = exec(reader_las() + mesh + transform_with(mesh) + summarise(), on = f)
  expect_equal(ans$npoints, 69171)

  ans = exec(reader_las() + mesh + transform_with(mesh, extrapolate = TRUE) + summarise(), on = f)
  expect_equal(ans$npoints, 73403)
})

test_that("tw extrapolate works without triangulation (fewer than 3 points) (#270)",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  # Only the two ground points with the lowest X: the triangulation is not built
  tri   = triangulate(filter = c("Classification == 2", "X < 273357.3"))
  eb    = add_extrabytes("double", "ext", "")
  init  = edit_attribute(attribute = "ext", value = -1)
  ext   = transform_with(tri, operator = "=", store_in_attribute = "ext", extrapolate = TRUE, rmax = Inf)
  read  = callback(function(data) data, expose = "xyzcE", no_las_update = TRUE)

  # The warnings of lasR are printed on stderr
  out = capture.output(las <- exec(reader_las() + tri + eb + init + ext + read, on = f), type = "message")
  expect_true(any(grepl("No Delaunay triangulation. Values were extrapolated from the 2 triangulated points", out)))

  g = las[las$Classification == 2 & las$X < 273357.3,]
  expect_equal(nrow(g), 2)

  # Fewer than k = 3 vertices: the 2 vertices are used. A vertex gets its own value.
  expect_true(all(las$ext != -1))
  expect_identical(las$ext[las$Classification == 2 & las$X < 273357.3], g$Z)
  i = seq(1, nrow(las), by = 97)
  expected = mapply(idw, las$X[i], las$Y[i], MoreArgs = list(gx = g$X, gy = g$Y, gz = g$Z, rmax = Inf))
  expect_equal(las$ext[i], expected, tolerance = 1e-8)

  # Without extrapolation all the points are removed
  out = capture.output(ans <- exec(reader_las() + tri + transform_with(tri) + summarise(), on = f), type = "message")
  expect_equal(ans$npoints, 0)
  expect_true(any(grepl("No Delaunay triangulation. All points were discarded", out)))

  # rmax = 100 does not reach the farthest points. rmax = Inf reaches all of them.
  dmin = pmin(sqrt((las$X - g$X[1])^2 + (las$Y - g$Y[1])^2), sqrt((las$X - g$X[2])^2 + (las$Y - g$Y[2])^2))
  expect_true(any(dmin > 100))
  ans = exec(reader_las() + tri + transform_with(tri, extrapolate = TRUE, rmax = 100) + summarise(), on = f)
  expect_equal(ans$npoints, sum(dmin <= 100))
  ans = exec(reader_las() + tri + transform_with(tri, extrapolate = TRUE, rmax = Inf) + summarise(), on = f)
  expect_equal(ans$npoints, 73403)
})

test_that("tw extrapolate is only supported with a triangulation, a logical extrapolate and a positive rmax (#270)",
{
  f <- system.file("extdata", "Topography.las", package="lasR")

  mesh = triangulate(filter = keep_ground())
  dtm  = rasterize(1, mesh, ofile = "")
  m    = diag(4)

  expect_error(transform_with(dtm, extrapolate = TRUE), "only supported with a triangulation")
  expect_error(transform_with(m, extrapolate = TRUE), "only supported with a triangulation")
  expect_error(transform_with(mesh, extrapolate = NA), "'extrapolate' must be TRUE or FALSE")
  expect_error(transform_with(mesh, extrapolate = "yes"), "'extrapolate' must be TRUE or FALSE")

  # rmax is checked even without extrapolation: NA, NaN and values <= 0 are rejected (Inf means no limit)
  msg = "'rmax' must be a number greater than 0"
  expect_error(transform_with(mesh, rmax = NA), msg)
  expect_error(transform_with(mesh, extrapolate = TRUE, rmax = 0), msg)
  expect_error(hag(rmax = c(1, 2)), msg)
  expect_s3_class(transform_with(mesh, rmax = Inf), "PipelinePtr")
  expect_output(print(transform_with(mesh, extrapolate = TRUE, rmax = Inf)), "rmax : Inf")

  # The same checks in C++, for the users of the JSON and Python APIs
  info = lasR:::.APIOPERATIONS$get_stage_info(dtm)
  bad = lasR:::.APISTAGES$transform_with(info$uid, "-", "", TRUE, TRUE, 50)
  expect_error(exec(reader_las() + mesh + dtm + bad, on = f), "only supported with a triangulation")

  info = lasR:::.APIOPERATIONS$get_stage_info(mesh)
  expect_error(lasR:::.APISTAGES$transform_with(info$uid, "-", "", TRUE, FALSE, NaN), "Invalid argument 'rmax'")
})
