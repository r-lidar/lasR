if (has_omp_support()) set_parallel_strategy(concurrent_files(2))

read_las = function(f, expose = "*")
{
  load = function(data) { return(data) }
  call = callback(load, expose, no_las_update = TRUE)
  return (exec(call, f))
}

test_that("Has openmp support",
{
  skip_on_os("mac")
  expect_true(has_omp_support())
})

# std::shuffle is implementation-defined. Toolchains based on LLVM libc++ (macOS, Windows ARM64
# with llvm-mingw Rtools) produce a different permutation than libstdc++, leading to different
# but equally valid outcomes for random sampling.
skip_if_libcxx_shuffle = function()
{
  skip_on_os("mac")
  if (.Platform$OS.type == "windows" && R.version$arch == "aarch64")
    skip("std::shuffle differs on Windows ARM64 (libc++)")
}
