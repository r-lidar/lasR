#' Height Above Ground (HAG)
#'
#' Normalize the point cloud using \link{triangulate} and \link{transform_with}. This process involves
#' triangulating the ground points and then using `transform_with` to linearly interpolate the elevation
#' for each point within the corresponding triangles. The `normalize()` function modifies the Z elevation
#' values, effectively flattening the topography and normalizing the point cloud based on Height Above Ground (HAG).
#' In contrast, the `hag()` function records the HAG in an extrabyte attribute named 'HAG', while preserving
#' the original Z coordinates (Height Above Sea Level).\cr\cr
#' Points that are not covered by the triangulation of the ground points, typically at the edges of a
#' file processed without buffer, are removed. With `extrapolate = TRUE` they get instead a value
#' extrapolated from the nearest ground points if a ground point is within `rmax`
#' (see \link{transform_with}).
#'
#' @param extrapolate bool. If `TRUE`, the points not covered by the triangulation get a value
#' extrapolated from the nearest ground points within `rmax` instead of being removed. See
#' \link{transform_with}.
#' @param rmax numeric. Used with `extrapolate = TRUE`. Maximum 2D distance, in the units of the
#' coordinate reference system, between a point and the ground points used to extrapolate its value.
#' `Inf` for no limit.
#'
#' @examples
#' f <- system.file("extdata", "Topography.las", package="lasR")
#' pipeline <- reader() + normalize() + write_las()
#' exec(pipeline, on = f)
#'
#' # keep the points outside the triangulation of the ground points
#' pipeline <- reader() + hag(extrapolate = TRUE) + write_las()
#' exec(pipeline, on = f)
#' @seealso
#' \link{triangulate}
#' \link{transform_with}
#' @export
#' @md
#' @rdname hag
normalize = function(extrapolate = FALSE, rmax = 50)
{
  tri <- triangulate(filter = keep_ground_and_water())
  trans <- transform_with(tri, extrapolate = extrapolate, rmax = rmax)
  pipeline <- tri + trans
  return(pipeline)
}

#' @rdname hag
#' @export
hag = function(extrapolate = FALSE, rmax = 50)
{
  tri <- triangulate(filter = keep_ground_and_water())
  extra <- add_extrabytes("int", "HAG", "Height Above Ground")
  trans <- transform_with(tri, store_in_attribute = "HAG", extrapolate = extrapolate, rmax = rmax)
  pipeline <- tri + extra + trans
}


#' Digital Terrain Model
#'
#' Create a Digital Terrain Model using \link{triangulate} and \link{rasterize}.
#'
#' @param res numeric. The resolution of the raster.
#' @param add_class integer. By default it triangulates using ground and water points (classes 2 and 9).
#' It is possible to provide additional classes.
#' @template param-ofile
#'
#' @examples
#' f <- system.file("extdata", "Topography.las", package="lasR")
#' pipeline <- reader() + dtm()
#' exec(pipeline, on = f)
#' @seealso
#' \link{triangulate}
#' \link{rasterize}
#' @export
dtm = function(res = 1, add_class = NULL, ofile = temptif())
{
  filter = keep_ground_and_water()
  if (!is.null(add_class)) filter <- filter + keep_class(add_class)
  tin <- triangulate(filter = filter)
  chm <- rasterize(res, tin, ofile = ofile)
  return(tin+chm)
}

#' Digital Surface Model
#'
#' Digital Surface Model using \link{triangulate} and \link{rasterize}. `chm()` is a alias to `dsm()`
#' but is misleading because it actually computes a DSM and does not include a normalization step.
#' `chm()` is deprecated. Technically `dsm(tin = TRUE)` is simply the association of the stage `triangulate()`
#' and `rasterize()` while `dsm(tin = FALSE)` is simply an alias to `rasterize("max")`.
#'
#' @param res numeric. The resolution of the raster.
#' @param tin bool. By default the DSM is a point-to-raster based methods i.e. each pixel is
#' assigned the elevation of the highest point. If `tin = TRUE` the CHM is a triangulation-based
#' model. The first returns are triangulated and interpolated.
#' @template param-ofile
#'
#' @examples
#' f <- system.file("extdata", "Topography.las", package="lasR")
#' pipeline <- reader() + dsm()
#' exec(pipeline, on = f)
#' @seealso
#' \link{triangulate}
#' \link{rasterize}
#' @export
#' @md
dsm = function(res = 1, tin = FALSE, ofile = tempfile(fileext = ".tif"))
{
  if (tin)
  {
    tin <- triangulate(filter = keep_first())
    chm_tin <- rasterize(res, tin, ofile = ofile)
    pipeline <- tin + chm_tin
  }
  else
  {
    pipeline <- rasterize(res, "max", ofile = ofile)
  }

  return(pipeline)
}

#' @export
#' @rdname dsm
chm = dsm