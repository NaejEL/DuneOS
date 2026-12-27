#pragma once
#include <stdint.h>
uint8_t _regi2c_impl_read(uint8_t block, uint8_t host, uint8_t reg);
uint8_t _regi2c_impl_read_mask(uint8_t block, uint8_t host, uint8_t reg, uint8_t msb, uint8_t lsb);
void    _regi2c_impl_write(uint8_t block, uint8_t host, uint8_t reg, uint8_t data);
void    _regi2c_impl_write_mask(uint8_t block, uint8_t host, uint8_t reg, uint8_t msb, uint8_t lsb, uint8_t data);
