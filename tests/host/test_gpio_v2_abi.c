/*
 * test_gpio_v2_abi.c — gpio_ioctl.h carries Linux's <linux/gpio.h> v2 uAPI
 * (ADR 019): struct sizes, field offsets and ioctl numbers equal the kernel's.
 * The constants below are transcribed from Linux 6.6's include/uapi/linux/gpio.h
 * (struct layouts) and its _IOR/_IOWR(0xB4, nr, type) expansions.
 */
#include <stddef.h>

#include "duneos/gpio_ioctl.h"
#include "tassert.h"

static void test_struct_layouts_equal_linux(void)
{
    CHECK_INT(sizeof(struct gpiochip_info), 68);
    CHECK_INT(offsetof(struct gpiochip_info, name), 0);
    CHECK_INT(offsetof(struct gpiochip_info, label), 32);
    CHECK_INT(offsetof(struct gpiochip_info, lines), 64);

    CHECK_INT(sizeof(struct gpio_v2_line_values), 16);
    CHECK_INT(offsetof(struct gpio_v2_line_values, bits), 0);
    CHECK_INT(offsetof(struct gpio_v2_line_values, mask), 8);

    CHECK_INT(sizeof(struct gpio_v2_line_attribute), 16);
    CHECK_INT(offsetof(struct gpio_v2_line_attribute, id), 0);
    CHECK_INT(offsetof(struct gpio_v2_line_attribute, padding), 4);
    CHECK_INT(offsetof(struct gpio_v2_line_attribute, flags), 8);
    CHECK_INT(offsetof(struct gpio_v2_line_attribute, values), 8);
    CHECK_INT(offsetof(struct gpio_v2_line_attribute, debounce_period_us), 8);

    CHECK_INT(sizeof(struct gpio_v2_line_config_attribute), 24);
    CHECK_INT(offsetof(struct gpio_v2_line_config_attribute, mask), 16);

    CHECK_INT(sizeof(struct gpio_v2_line_config), 272);
    CHECK_INT(offsetof(struct gpio_v2_line_config, flags), 0);
    CHECK_INT(offsetof(struct gpio_v2_line_config, num_attrs), 8);
    CHECK_INT(offsetof(struct gpio_v2_line_config, padding), 12);
    CHECK_INT(offsetof(struct gpio_v2_line_config, attrs), 32);

    CHECK_INT(sizeof(struct gpio_v2_line_request), 592);
    CHECK_INT(offsetof(struct gpio_v2_line_request, offsets), 0);
    CHECK_INT(offsetof(struct gpio_v2_line_request, consumer), 256);
    CHECK_INT(offsetof(struct gpio_v2_line_request, config), 288);
    CHECK_INT(offsetof(struct gpio_v2_line_request, num_lines), 560);
    CHECK_INT(offsetof(struct gpio_v2_line_request, event_buffer_size), 564);
    CHECK_INT(offsetof(struct gpio_v2_line_request, padding), 568);
    CHECK_INT(offsetof(struct gpio_v2_line_request, fd), 588);

    CHECK_INT(sizeof(struct gpio_v2_line_info), 256);
    CHECK_INT(offsetof(struct gpio_v2_line_info, name), 0);
    CHECK_INT(offsetof(struct gpio_v2_line_info, consumer), 32);
    CHECK_INT(offsetof(struct gpio_v2_line_info, offset), 64);
    CHECK_INT(offsetof(struct gpio_v2_line_info, num_attrs), 68);
    CHECK_INT(offsetof(struct gpio_v2_line_info, flags), 72);
    CHECK_INT(offsetof(struct gpio_v2_line_info, attrs), 80);
    CHECK_INT(offsetof(struct gpio_v2_line_info, padding), 240);

    CHECK_INT(sizeof(struct gpio_v2_line_event), 48);
    CHECK_INT(offsetof(struct gpio_v2_line_event, timestamp_ns), 0);
    CHECK_INT(offsetof(struct gpio_v2_line_event, id), 8);
    CHECK_INT(offsetof(struct gpio_v2_line_event, offset), 12);
    CHECK_INT(offsetof(struct gpio_v2_line_event, seqno), 16);
    CHECK_INT(offsetof(struct gpio_v2_line_event, line_seqno), 20);
    CHECK_INT(offsetof(struct gpio_v2_line_event, padding), 24);
}

static void test_ioctl_numbers_equal_linux(void)
{
    CHECK(GPIO_GET_CHIPINFO_IOCTL       == 0x8044B401u);
    CHECK(GPIO_V2_GET_LINEINFO_IOCTL    == 0xC100B405u);
    CHECK(GPIO_V2_GET_LINE_IOCTL        == 0xC250B407u);
    CHECK(GPIO_V2_LINE_SET_CONFIG_IOCTL == 0xC110B40Du);
    CHECK(GPIO_V2_LINE_GET_VALUES_IOCTL == 0xC010B40Eu);
    CHECK(GPIO_V2_LINE_SET_VALUES_IOCTL == 0xC010B40Fu);
}

static void test_flags_and_ids_equal_linux(void)
{
    CHECK(GPIO_V2_LINE_FLAG_USED           == 1ULL << 0);
    CHECK(GPIO_V2_LINE_FLAG_ACTIVE_LOW     == 1ULL << 1);
    CHECK(GPIO_V2_LINE_FLAG_INPUT          == 1ULL << 2);
    CHECK(GPIO_V2_LINE_FLAG_OUTPUT         == 1ULL << 3);
    CHECK(GPIO_V2_LINE_FLAG_EDGE_RISING    == 1ULL << 4);
    CHECK(GPIO_V2_LINE_FLAG_EDGE_FALLING   == 1ULL << 5);
    CHECK(GPIO_V2_LINE_FLAG_BIAS_PULL_UP   == 1ULL << 8);
    CHECK(GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN == 1ULL << 9);
    CHECK(GPIO_V2_LINE_FLAG_BIAS_DISABLED  == 1ULL << 10);
    CHECK_INT(GPIO_V2_LINE_ATTR_ID_FLAGS, 1);
    CHECK_INT(GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES, 2);
    CHECK_INT(GPIO_V2_LINE_ATTR_ID_DEBOUNCE, 3);
    CHECK_INT(GPIO_V2_LINE_EVENT_RISING_EDGE, 1);
    CHECK_INT(GPIO_V2_LINE_EVENT_FALLING_EDGE, 2);
    CHECK_INT(GPIO_V2_LINES_MAX, 64);
    CHECK_INT(GPIO_V2_LINE_NUM_ATTRS_MAX, 10);
}

int main(void)
{
    test_struct_layouts_equal_linux();
    test_ioctl_numbers_equal_linux();
    test_flags_and_ids_equal_linux();
    return t_report("test_gpio_v2_abi");
}
