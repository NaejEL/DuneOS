# i2cget

```
$ i2cget -y 0 0x68 0x75
0x71
$ i2cget -y 0 0x68 0x3b i 6
0x00 0x01 0x02 0x03 0x04 0x05
$ i2cget -y 0 0x55 0x08 w
0x0fa0
```

`i2cget [-f] [-y] [-a] BUS ADDR [REG [MODE [LENGTH]]]`, modes `b`, `w`, `c`, `i` (1 to 32 bytes). Texts and exit statuses are i2c-tools': 2 for `Error: Read failed`.

Deviations: `-y` is required (no prompt to ask on); `-f` is accepted and changes nothing; mode `s`, `-m`, `-r` and the `p` suffix are refused by name. A 16-bit register is `i2ctransfer`.
