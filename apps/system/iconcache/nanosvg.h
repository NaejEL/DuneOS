/* Lets the renderer sources under tools/iconproto, which include "nanosvg.h" with
 * -Ithird_party/nanosvg, build as app sources (the app's directory is on the
 * include path; sources: entries add no other). */
#include "../../../third_party/nanosvg/nanosvg.h"
