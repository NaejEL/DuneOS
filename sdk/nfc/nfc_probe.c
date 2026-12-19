/*
 * nfc_probe — see <duneos/nfc_probe.h>.
 */

#include "duneos/nfc_probe.h"
#include "duneos/nfc_card.h"

#include <errno.h>
#include <stdio.h>

static void put(nfc_probe_say_t say, void *ctx, const char *line)
{
    if (say) say(ctx, line);
}

int nfc_probe(pn532_t *nfc, nfc_probe_say_t say, void *ctx)
{
    char line[NFC_PROBE_LINE_MAX];
    pn532_fw_t fw;
    int rc = nfc ? pn532_wake(nfc) : -EINVAL;
    if (rc == 0) rc = pn532_get_firmware(nfc, &fw);
    if (rc < 0) {
        snprintf(line, sizeof(line), "PN532 no answer (%d)", rc);
        put(say, ctx, line);
        return rc;
    }
    snprintf(line, sizeof(line), "PN532 IC 0x%02X firmware %u.%u support 0x%02X",
             fw.ic, fw.ver, fw.rev, fw.support);
    put(say, ctx, line);

    if (pn532_list_start(nfc) < 0) return 0;
    for (uint32_t waited = 0; waited < NFC_PROBE_WAIT_MS; waited += NFC_PROBE_SLICE_MS) {
        pn532_target_t t;
        int got = pn532_list_poll(nfc, &t, NFC_PROBE_SLICE_MS);
        if (got == -ETIMEDOUT) continue;
        if (got == 1) {
            nfc_type_t type = nfc_card_identify(t.atqa, t.sak);
            snprintf(line, sizeof(line), "card: %s uid_len %u",
                     type == NFC_TYPE_NONE ? "unknown" : nfc_type_name(type), t.uid_len);
            put(say, ctx, line);
            pn532_release(nfc, 0);
        }
        return 0;
    }
    pn532_abort(nfc);
    return 0;
}
