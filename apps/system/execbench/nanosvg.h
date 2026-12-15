/* The renderer sources under tools/iconproto include "nanosvg.h" with
 * -Ithird_party/nanosvg; as app sources they find it through the app's
 * directory instead (same shim as apps/system/iconcache). */
#include "../../../../third_party/nanosvg/nanosvg.h"
