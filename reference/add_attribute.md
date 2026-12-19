# Add attributes to a point cloud

Modify the memory layout of the point cloud to add an attributes to a
point cloud. Values are zeroed: the underlying point cloud is edited to
support a new extrabyte attribute. This new attribute can be populated
later in another stage. If the point cloud already has an attribute with
the same name and the same definition (type, scale, offset, description)
the existing attribute is reused. If the definition differs the stage
fails: use `remove_attribute()` first to overwrite it.

## Usage

``` r
add_extrabytes(data_type, name, description, scale = 1, offset = 0)

keep_attributes(names)

remove_attribute(name)

remove_attributes(names)
```

## Arguments

- data_type:

  character. The data type of the extra bytes attribute. Can be "uchar",
  "char", "ushort", "short", "uint", "int", "uint64", "int64", "float",
  "double".

- name:

  character. The name of the attribute to add or remove to the file.

- description:

  character. A short description of the extra bytes attribute to add to
  the file (32 characters).

- scale, offset:

  numeric. The scale and offset of the data. See LAS specification.
  Leave unchanged if not working with LAS files.

- names:

  character vector. The names of attribute to add or remove to the file.

## Value

This stage transforms the point cloud in the pipeline. It consequently
returns nothing.

## Examples

``` r
f <- system.file("extdata", "Example.las", package = "lasR")
fun <- function(data) { data$RAND <- runif(nrow(data), 0, 100); return(data) }
pipeline <- reader() +
  add_extrabytes("float", "RAND", "Random numbers") +
  callback(fun, expose = "xyz")
exec(pipeline, on = f)
#> NULL
```
