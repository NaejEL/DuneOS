# shot

```
$ shot arm
$ shot mypic
```

`shot [arm | off | STEM]` saves what the screen shows, from `/dev/shot0`.

No Linux counterpart: on Linux you read `/dev/fb0`, but the small boards keep no copy of the screen, so drawing must be recorded first (`shot arm`). See "Names with no Linux counterpart" in ADR 083.
