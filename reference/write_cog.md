# Write a Cloud Optimized GeoTIFF

Copies the raster produced by another stage into a Cloud Optimized
GeoTIFF (COG). A COG cannot be written chunk by chunk. The source raster
is written on disk as usual, and it is copied into a COG once all the
chunks have been processed. The COG is compressed with ZSTD and contains
overviews.

## Usage

``` r
write_cog(raster, ofile = temptif(), resampling = "bilinear")
```

## Arguments

- raster:

  LASRalgorithm. A stage that produces a raster.

- ofile:

  character. The path of the COG file, with extension `.tif`. It must be
  different from the file of the source raster.

- resampling:

  character. The resampling method used to compute the overviews. Can be
  'nearest', 'bilinear', 'cubic', 'cubicspline', 'lanczos', 'average' or
  'mode'.

## Value

This stage produces a raster.

## Details

The source raster can be written in a single file, in one file per chunk
(`ofile` with a wildcard `*`), or in one file per chunk combined into a
VRT (`ofile = "dtm.vrt"`). The files per chunk are combined into a
single COG. A source raster stored only in memory (`ofile = ""`) is not
supported. By default the source raster is written in a temporary file,
so only the COG needs to be kept.

## Examples

``` r
f <- system.file("extdata", "Topography.las", package = "lasR")

chm <- rasterize(1, "max")
cog <- write_cog(chm, ofile = tempfile(fileext = ".tif"))
ans <- exec(reader() + chm + cog, on = f)
ans
#> $rasterize
#> class       : SpatRaster
#> size        : 286, 286, 1  (nrow, ncol, nlyr)
#> resolution  : 1, 1  (x, y)
#> extent      : 273357, 273643, 5274357, 5274643  (xmin, xmax, ymin, ymax)
#> coord. ref. : NAD83(CSRS) / MTM zone 7 (EPSG:2949)
#> source      : file21866c5b124d.tif
#> name        : max
#> 
#> $write_cog
#> class       : SpatRaster
#> size        : 286, 286, 1  (nrow, ncol, nlyr)
#> resolution  : 1, 1  (x, y)
#> extent      : 273357, 273643, 5274357, 5274643  (xmin, xmax, ymin, ymax)
#> coord. ref. : NAD83(CSRS) / MTM zone 7 (EPSG:2949)
#> source      : file21865dd8521e.tif
#> name        : max
#> 
```
