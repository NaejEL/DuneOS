/*
 * test_nfc_card — type identification, Classic geometry and the write-safety
 * validators of sdk/nfc/nfc_card.c.
 */

#include <stdint.h>
#include <string.h>

#include "duneos/nfc_card.h"
#include "tassert.h"

static void test_geometry(void)
{
    CHECK_INT(nfc_classic_blocks(NFC_TYPE_CLASSIC_MINI), 20);
    CHECK_INT(nfc_classic_blocks(NFC_TYPE_CLASSIC_1K), 64);
    CHECK_INT(nfc_classic_blocks(NFC_TYPE_CLASSIC_4K), 256);
    CHECK_INT(nfc_classic_blocks(NFC_TYPE_NTAG215), 0);
    CHECK_INT(nfc_classic_sectors(NFC_TYPE_CLASSIC_MINI), 5);
    CHECK_INT(nfc_classic_sectors(NFC_TYPE_CLASSIC_1K), 16);
    CHECK_INT(nfc_classic_sectors(NFC_TYPE_CLASSIC_4K), 40);

    CHECK_INT(nfc_classic_sector_of(0), 0);
    CHECK_INT(nfc_classic_sector_of(3), 0);
    CHECK_INT(nfc_classic_sector_of(4), 1);
    CHECK_INT(nfc_classic_sector_of(63), 15);
    CHECK_INT(nfc_classic_sector_of(127), 31);
    CHECK_INT(nfc_classic_sector_of(128), 32);
    CHECK_INT(nfc_classic_sector_of(143), 32);
    CHECK_INT(nfc_classic_sector_of(144), 33);
    CHECK_INT(nfc_classic_sector_of(255), 39);

    CHECK_INT(nfc_classic_first_block(0), 0);
    CHECK_INT(nfc_classic_first_block(31), 124);
    CHECK_INT(nfc_classic_first_block(32), 128);
    CHECK_INT(nfc_classic_first_block(39), 240);
    CHECK_INT(nfc_classic_sector_blocks(31), 4);
    CHECK_INT(nfc_classic_sector_blocks(32), 16);
    CHECK_INT(nfc_classic_trailer_block(0), 3);
    CHECK_INT(nfc_classic_trailer_block(15), 63);
    CHECK_INT(nfc_classic_trailer_block(32), 143);
    CHECK_INT(nfc_classic_trailer_block(39), 255);

    CHECK(nfc_classic_is_trailer(3));
    CHECK(!nfc_classic_is_trailer(2));
    CHECK(nfc_classic_is_trailer(255));
    CHECK(!nfc_classic_is_trailer(254));
    CHECK(nfc_classic_is_trailer(143));
    CHECK(!nfc_classic_is_trailer(128));
}

static void test_identify(void)
{
    CHECK_INT(nfc_card_identify(0x0004, 0x08), NFC_TYPE_CLASSIC_1K);
    CHECK_INT(nfc_card_identify(0x0002, 0x18), NFC_TYPE_CLASSIC_4K);
    CHECK_INT(nfc_card_identify(0x0004, 0x09), NFC_TYPE_CLASSIC_MINI);
    CHECK_INT(nfc_card_identify(0x0044, 0x00), NFC_TYPE_UL);
    CHECK_INT(nfc_card_identify(0x0344, 0x20), NFC_TYPE_ISO4A);
    CHECK_INT(nfc_card_identify(0x0004, 0x28), NFC_TYPE_ISO4A);
    CHECK_INT(nfc_card_identify(0x1234, 0x01), NFC_TYPE_ISO3A);
    CHECK_INT(nfc_card_identify(0x0004, 0x00), NFC_TYPE_ISO3A);
}

static void test_version(void)
{
    static const uint8_t n213[] = { 0x00, 0x04, 0x04, 0x02, 0x01, 0x00, 0x0F, 0x03 };
    static const uint8_t n215[] = { 0x00, 0x04, 0x04, 0x02, 0x01, 0x00, 0x11, 0x03 };
    static const uint8_t n216[] = { 0x00, 0x04, 0x04, 0x02, 0x01, 0x00, 0x13, 0x03 };
    static const uint8_t ul11[] = { 0x00, 0x04, 0x03, 0x01, 0x01, 0x00, 0x0B, 0x03 };
    static const uint8_t ul21[] = { 0x00, 0x04, 0x03, 0x01, 0x01, 0x00, 0x0E, 0x03 };
    static const uint8_t junk[] = { 0x00, 0x04, 0x09, 0x01, 0x01, 0x00, 0x0E, 0x03 };
    CHECK_INT(nfc_card_from_version(n213), NFC_TYPE_NTAG213);
    CHECK_INT(nfc_card_from_version(n215), NFC_TYPE_NTAG215);
    CHECK_INT(nfc_card_from_version(n216), NFC_TYPE_NTAG216);
    CHECK_INT(nfc_card_from_version(ul11), NFC_TYPE_UL11);
    CHECK_INT(nfc_card_from_version(ul21), NFC_TYPE_UL21);
    CHECK_INT(nfc_card_from_version(NULL), NFC_TYPE_UL);
    CHECK_INT(nfc_card_from_version(junk), NFC_TYPE_NONE);

    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_NTAG213), 45);
    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_NTAG215), 135);
    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_NTAG216), 231);
    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_UL11), 20);
    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_UL21), 41);
    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_UL), 16);
    CHECK_INT(nfc_ul_pages_total(NFC_TYPE_CLASSIC_1K), 0);
}

static void test_names(void)
{
    for (nfc_type_t t = NFC_TYPE_ISO3A; t <= NFC_TYPE_NTAG216; t++)
        CHECK_INT(nfc_type_from_name(nfc_type_name(t)), t);
    CHECK_INT(nfc_type_from_name("Mifare Classic"), NFC_TYPE_CLASSIC_1K);
    CHECK_INT(nfc_type_from_name("NTAG/Ultralight"), NFC_TYPE_UL);
    CHECK_INT(nfc_type_from_name("Toaster"), NFC_TYPE_NONE);
    CHECK_INT(nfc_classic_from_size_name("4K"), NFC_TYPE_CLASSIC_4K);
    CHECK_INT(nfc_classic_from_size_name("Mini"), NFC_TYPE_CLASSIC_MINI);
    CHECK_INT(nfc_classic_from_size_name("2K"), NFC_TYPE_NONE);
}

static void test_validators(void)
{
    uint8_t b0[16] = { 0x5C, 0xB1, 0x5C, 0x1A, 0xAB, 0x08, 0x04 };
    CHECK(nfc_block0_valid(b0, 4));
    b0[4] ^= 1;
    CHECK(!nfc_block0_valid(b0, 4));
    uint8_t b7[16] = { 0x04, 1, 2, 3, 4, 5, 6 };
    CHECK(nfc_block0_valid(b7, 7));
    b7[0] = 0x88;
    CHECK(!nfc_block0_valid(b7, 7));
    CHECK(!nfc_block0_valid(b0, 5));

    static const uint8_t factory[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x07,
                                         0x80, 0x69, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    CHECK(nfc_trailer_access_valid(factory));
    CHECK(nfc_trailer_keyb_readable(factory));

    for (int byte = 6; byte <= 8; byte++) {
        for (int bit = 0; bit < 8; bit++) {
            uint8_t t[16];
            memcpy(t, factory, 16);
            t[byte] ^= (uint8_t)(1u << bit);
            CHECK(!nfc_trailer_access_valid(t));
        }
    }

    /* C1C2C3 = 1 0 0 on the trailer: key B is not readable. */
    static const uint8_t locked[16] = { 0, 0, 0, 0, 0, 0, 0xF7, 0x8F, 0x00, 0x69 };
    CHECK(nfc_trailer_access_valid(locked));
    CHECK(!nfc_trailer_keyb_readable(locked));
}

static void test_model(void)
{
    static nfc_dev_t d;
    nfc_dev_init(&d, NFC_TYPE_NTAG215);
    CHECK_INT(d.u.ul.pages_total, 135);
    nfc_dev_init(&d, NFC_TYPE_CLASSIC_1K);
    CHECK(!nfc_classic_block_known(&d, 3));
    uint8_t blk[16] = { 1, 2, 3 };
    nfc_classic_set_block(&d, 3, blk);
    CHECK(nfc_classic_block_known(&d, 3));
    CHECK_INT(d.u.cl.data[3 * 16 + 2], 3);
    nfc_classic_set_block(&d, 400, blk);
    CHECK(!nfc_classic_block_known(&d, 400));
}

int main(void)
{
    test_geometry();
    test_identify();
    test_version();
    test_names();
    test_validators();
    test_model();
    return t_report("test_nfc_card");
}
