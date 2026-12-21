read_sorted = function(f)
{
  d = read_las(f)
  d = d[do.call(order, unname(d)), ]
  rownames(d) = NULL
  d
}

npoints_per_depth = function(f, depths = 0:5)
{
  sapply(depths, function(d) exec(reader(depth = d) + summarise(), on = f)$npoints)
}

bcts = list.files(system.file("extdata", "bcts", package = "lasR"), pattern = "\\.laz$", full.names = TRUE)
read5 = reader(filter = "-keep_every_nth 5")

test_that("experimental COPC writer writes the same points as the default writer",
{
  f = system.file("extdata", "Topography.las", package = "lasR")
  o1 = tempfile(fileext = ".copc.laz")
  o2 = tempfile(fileext = ".copc.laz")
  exec(write_copc(o1, max_depth = 3), on = f)
  exec(write_copc(o2, max_depth = 3, experimental_writer = TRUE), on = f)

  a = read_sorted(o1)
  b = read_sorted(o2)
  expect_equal(nrow(b), 73403L)
  expect_equal(a, b)
  expect_false(unname(tools::md5sum(o1)) == unname(tools::md5sum(o2)))

  cols = c("X", "Y", "Z", "gpstime", "Intensity", "ReturnNumber", "Classification")
  i = read_las(f)[cols]
  b = b[cols]
  expect_equal(b[do.call(order, unname(b)), ], i[do.call(order, unname(i)), ], ignore_attr = TRUE)
})

test_that("experimental COPC writer converts the point format and keeps extra bytes",
{
  f = system.file("extdata", "extra_byte.las", package = "lasR")
  o1 = tempfile(fileext = ".copc.laz")
  o2 = tempfile(fileext = ".copc.laz")
  exec(write_copc(o1), on = f)
  exec(write_copc(o2, experimental_writer = TRUE), on = f)
  expect_equal(read_sorted(o1), read_sorted(o2))
  expect_true("Amplitude" %in% names(read_las(o2)))

  f = system.file("extdata", "Example.las", package = "lasR")
  exec(add_rgb() + write_copc(o1), on = f)
  exec(add_rgb() + write_copc(o2, experimental_writer = TRUE), on = f)
  expect_equal(read_sorted(o1), read_sorted(o2))
  expect_true(all(c("R", "G", "B") %in% names(read_las(o2))))
})

test_that("experimental COPC writer writes a hierarchy readable by depth",
{
  f = system.file("extdata", "Topography.las", package = "lasR")
  o = tempfile(fileext = ".copc.laz")
  exec(write_copc(o, max_depth = 3, experimental_writer = TRUE), on = f)

  n = npoints_per_depth(o, 0:4)
  expect_true(all(diff(n) >= 0))
  expect_true(n[1] < n[3])
  expect_equal(n[4], 73403L)
  expect_equal(n[5], 73403L)
})

test_that("experimental COPC writer merges several files",
{
  o1 = tempfile(fileext = ".copc.laz")
  o2 = tempfile(fileext = ".copc.laz")
  exec(read5 + write_copc(o1), on = bcts)
  exec(read5 + write_copc(o2, experimental_writer = TRUE), on = bcts)

  b = read_sorted(o2)
  expect_equal(nrow(b), 566868L)
  expect_equal(read_sorted(o1), b)
  expect_equal(npoints_per_depth(o2, 5), 566868)
})

test_that("experimental COPC writer works with a tiny memory budget",
{
  o1 = tempfile(fileext = ".copc.laz")
  o2 = tempfile(fileext = ".copc.laz")
  exec(read5 + write_copc(o1, experimental_writer = TRUE), on = bcts)

  Sys.setenv(LASR_COPC_MEMORY_BUDGET = "100000")
  exec(read5 + write_copc(o2, experimental_writer = TRUE), on = bcts)
  Sys.unsetenv("LASR_COPC_MEMORY_BUDGET")

  expect_equal(read_sorted(o1), read_sorted(o2))
  expect_equal(list.files(dirname(o2), pattern = basename(o2)), basename(o2))
})

test_that("experimental COPC writer rebuilds the octree when points are outside the header",
{
  o1 = tempfile(fileext = ".copc.laz")
  o2 = tempfile(fileext = ".copc.laz")

  # All the points are moved
  m = matrix(c(1,0,0,0, 0,1,0,0, 0,0,1,0, 1e5,-2e5,500,1), 4, 4)
  exec(read5 + transform_with(m) + write_copc(o1), on = bcts)
  exec(read5 + transform_with(m) + write_copc(o2, experimental_writer = TRUE), on = bcts)
  expect_equal(read_sorted(o1), read_sorted(o2))

  # The second half of the points is moved after the first half was written in the temporary file
  shift = callback(function(data) { i = seq_len(nrow(data)) > nrow(data)/2; data$X[i] = data$X[i] + 3000; data }, expose = "x")
  exec(read5 + shift + write_copc(o1), on = bcts)
  Sys.setenv(LASR_COPC_MEMORY_BUDGET = "100000")
  exec(read5 + shift + write_copc(o2, experimental_writer = TRUE), on = bcts)
  Sys.unsetenv("LASR_COPC_MEMORY_BUDGET")
  expect_equal(read_sorted(o1), read_sorted(o2))
  expect_equal(list.files(dirname(o2), pattern = basename(o2)), basename(o2))
})

test_that("experimental COPC writer output does not depend on the order of the points",
{
  f = bcts[2]
  o1 = tempfile(fileext = ".copc.laz")
  o2 = tempfile(fileext = ".copc.laz")
  o3 = tempfile(fileext = ".copc.laz")
  exec(write_copc(o1, experimental_writer = TRUE), on = f)
  exec(write_copc(o2, experimental_writer = TRUE), on = f)
  exec(sort_points() + write_copc(o3, experimental_writer = TRUE), on = f)
  expect_equal(unname(tools::md5sum(o1)), unname(tools::md5sum(o2)))
  expect_equal(unname(tools::md5sum(o1)), unname(tools::md5sum(o3)))
})
