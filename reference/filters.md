# Point Filters

Filters are strings used in the `filter` argument of `lasR` stages to
process only the points of interest. Filters follow the format
'Attribute condition value(s)', e.g.: `Z > 2`, `Intensity < 155`,
`Classification == 2`, or `ReturnNumber == 1`.  
  
The available conditions include `>`, `<`, `>=`, `<=`, `==`, `!=`,
`%in%`, `%out%`, `%between%` and `%outside%`. The supported attributes
are any names of the attributes of the point cloud such as `X`, `Y`,
`Z`, `Intensity`, `gpstime`, `UserData`, `ReturnNumber`, `ScanAngle`,
`Amplitude` and so on.  
  
Valid filter strings are e.g. `Z > 2.5`, `UserData == 2`,
`Classification %in% 1 2 3`, `Z %between% 1 4`. Multiple conditions can
be combined with `c("Z >= 1", "Z <= 4")`. A point is retained only if it
satisfies all the conditions.  
  
`%between%` is inclusive on the lower bound and exclusive on the upper
bound: `Z %between% 1 4` retains the points with `1 <= Z < 4`, i.e. the
interval \[1, 4\[. To include both bounds, use two conditions such as
`c("Z >= 1", "Z <= 4")`. `%outside%` is the complement of the closed
interval: `Z %outside% 1 4` retains the points with `Z < 1` or
`Z > 4`.  
  
Note that filters never fail. If a filter references an attribute not
present in the point cloud (e.g., `Intensity < 50` in a point cloud
without intensity data), the attribute is treated as if it has a value
of 0. This behavior can impact conditions with typos like
`Itensity < 50` where all points would pass the test.  
  
For convenience, the most commonly used filters have corresponding
helper functions that return the appropriate filter string. Points that
satisfy the specified condition **are retained** for processing, while
others are ignored for the current stage. Note that, unlike the
`%between%` operator, `keep_z_between(x, y)` is inclusive on both bounds
(`Z >= x` and `Z <= y`), i.e. \[x, y\], and `drop_z_between(x, y)`
retains its complement (`Z %outside% x y`).

## Usage

``` r
keep_class(x)

drop_class(x)

keep_first()

drop_first()

keep_ground()

keep_ground_and_water()

drop_ground()

keep_noise()

drop_noise()

keep_z_above(x)

drop_z_above(x)

keep_z_below(x)

drop_z_below(x)

keep_z_between(x, y)

drop_z_between(x, y)

drop_duplicates()

# S3 method for class 'laslibfilter'
print(x, ...)

# S3 method for class 'laslibfilter'
e1 + e2
```

## Arguments

- x, y:

  numeric or integer as a function of the filter used.

- ...:

  Unused.

- e1, e2:

  lasR objects.

## Examples

``` r
f <- system.file("extdata", "Topography.las", package="lasR")
gnd = keep_class(c(2,9))
reader(gnd)
#> -----------
#> reader (uid:0b135c645748)
#>   filter : [Classification %in% 2 9] 
#>   output :  
#> -----------
#> 
triangulate(filter = keep_ground())
#> -----------
#> triangulate (uid:a76c0d3227b9)
#>   use_attribute : Z 
#>   max_edge : 0.00 
#>   filter : [Classification == 2] 
#>   output :  
#> -----------
#> 
rasterize(1, "max", filter = "Z > 5")
#> -----------
#> rasterize (uid:c414b08c0638)
#>   method : [max] 
#>   window : 1.00 
#>   res : 1.00 
#>   filter : [Z > 5] 
#>   output : /tmp/Rtmp2a6uPO/file217e657c2c48.tif 
#> -----------
#> 
```
