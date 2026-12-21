#pragma once

/*
 * Nominal timings of the pulse-distance protocols, shared by ir_decode.c and
 * ir_encode.c so a constant cannot drift between them. Marks and spaces in
 * microseconds; every protocol here sends its bits LSB-first and ends on one
 * more bit-mark.
 */

#include <stdint.h>

typedef struct {
    uint16_t hdr_mark, hdr_space, bit_mark, one_space, zero_space;
} ir_pdm_t;

static const ir_pdm_t IR_PDM_NEC      = { 9000, 4500,  562, 1687,  562 };
static const ir_pdm_t IR_PDM_SAMSUNG  = { 4500, 4500,  550, 1650,  550 };
static const ir_pdm_t IR_PDM_PIONEER  = { 8500, 4225,  500, 1500,  500 };
static const ir_pdm_t IR_PDM_RCA      = { 4000, 4000,  500, 2000, 1000 };
static const ir_pdm_t IR_PDM_KASEIKYO = { 3456, 1728,  432, 1296,  432 };

#define IR_NEC_RPT_SPACE 2250u

/* RC5: two half-bits of 889 us per bit. RC6: a unit of 444 us, a 6-unit leader
 * mark and a 2-unit leader space. */
#define IR_RC5_HALF      889u
#define IR_RC6_UNIT      444u
#define IR_RC6_LEAD_MARK 2666u
#define IR_RC6_LEAD_SPACE 889u

/* Sony SIRC: 2400/600 header, 1200 = 1 and 600 = 0 marks, 600 spaces. */
#define IR_SIRC_HDR_MARK  2400u
#define IR_SIRC_SPACE     600u
#define IR_SIRC_ONE_MARK  1200u
#define IR_SIRC_ZERO_MARK 600u
