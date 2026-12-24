# i2ctransfer

```
$ i2ctransfer -y 0 w2@0x29 0x01 0x0f r2
0x4a 0x12
```

`i2ctransfer [-f] [-y] [-a] BUS {r|w}LENGTH[@ADDR] [DATA...]...`, sent as one combined transfer (repeated start). The byte suffix `=` repeats the byte to the end of the message. This is how a 16-bit register is read.

Deviations: `-y` is required; `-f` changes nothing; the suffixes `+`, `-` and `p` are refused by name.
