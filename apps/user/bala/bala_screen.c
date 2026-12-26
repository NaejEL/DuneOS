#include "bala_screen.h"

#include <stddef.h>
#include <stdio.h>

bala_screen_text_t bala_screen_text(const bala_screen_in_t *in)
{
    bala_screen_text_t t = { NULL, NULL, in->rec_failed ? "SD recording failed: see dmesg" : in->no_sd ? "No SD: not recording" : NULL };
    if (!in->imu_ok) {
        t.headline = "SENSOR PROBLEM";
        t.instruction = "Sensor not answering, retrying";
    } else if (!in->base_ok) {
        t.headline = "BASE ASLEEP";
        t.instruction = "Press the button on the base";
    } else if (!in->motors_on) {
        t.headline = "MOTORS OFF";
        t.instruction = "OK opens the menu: Enable motors";
    } else {
        switch (in->mode) {
        case BALA_CALIB:
            t.headline = "HOLD STILL";
            t.instruction = "Keep the robot still";
            break;
        case BALA_IDLE:
            t.headline = "STAND UP";
            t.instruction = "Hold it upright and let go";
            break;
        case BALA_ARMING:
            t.headline = "ARMING";
            t.instruction = "Keep it upright";
            break;
        case BALA_RUN:
            t.headline = "RUN";
            t.instruction = "Balancing: BACK stops";
            break;
        default:
            t.headline = "FALLEN";
            t.instruction = "Stand it up to try again";
            break;
        }
    }
    return t;
}

const char *bala_screen_capture(bala_cap_t cap)
{
    switch (cap) {
    case BALA_CAP_OK:     return "balance point saved";
    case BALA_CAP_MOVING: return "capture refused: moving";
    case BALA_CAP_LEAN:   return "capture refused: too tilted";
    case BALA_CAP_MOTORS: return "capture refused: motors on";
    default:              return NULL;
    }
}
