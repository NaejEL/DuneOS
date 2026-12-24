# sha256sum

```text
sha256sum FILE...
```

Prints `HASH  NAME` for each file, as GNU `sha256sum` does. A file that cannot be read is named
on the error output and the exit status is 1. `dbt` uses it to check what it sent over the
serial line.
