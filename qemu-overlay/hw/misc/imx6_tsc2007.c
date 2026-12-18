/*
 * Minimal, opt-in XDJ-XZ TSC2007 converter.
 *
 * This speaks only the command/read protocol used by Pioneer's private
 * tsc2007_i2c driver: I2C3 address 0x48; X/Y/Z1/Z2 12-bit conversions and
 * PWRDOWN/PENIRQ re-arm.  Host pointer input reaches this device through
 * QEMU's normal absolute-input path, not a guest HID device or RBP hook.
 */
#include "qemu/osdep.h"
#include "hw/i2c/i2c.h"
#include "hw/core/irq.h"
#include "hw/misc/imx6_tsc2007.h"
#include "hw/core/qdev-properties.h"
#include "qemu/module.h"
#include "ui/input.h"

#define TSC2007_CMD_PWRDOWN 0x00
#define TSC2007_CMD_X       0xc4
#define TSC2007_CMD_Y       0xd4
#define TSC2007_CMD_Z1      0xe4
#define TSC2007_CMD_Z2      0xf4
#define TSC2007_ADC_MAX     0x0fff

struct IMX6XDJTSC2007State {
    I2CSlave parent_obj;

    qemu_irq penirq;
    QemuInputHandlerState *input;
    uint8_t command;
    uint8_t response_index;
    uint16_t conversion;
    uint16_t raw_x;
    uint16_t raw_y;
    bool have_x;
    bool have_y;
    bool button_down;
    bool contact;
    bool adc_active;
    bool sample_phase;
};

static uint16_t tsc2007_scale_axis(int value)
{
    uint64_t scaled;

    value = CLAMP(value, INPUT_EVENT_ABS_MIN, INPUT_EVENT_ABS_MAX);
    scaled = (uint64_t)value * TSC2007_ADC_MAX + INPUT_EVENT_ABS_MAX / 2;
    /* Keep X nonzero: the original driver's pressure equation requires it. */
    return MAX(1, (uint16_t)(scaled / INPUT_EVENT_ABS_MAX));
}

void imx6_xdj_tsc2007_drive_penirq(IMX6XDJTSC2007State *s)
{
    /* Board GPIO4_14 and the converter's PENIRQ are both active-low. */
    if (s->penirq) {
        qemu_set_irq(s->penirq, s->contact && !s->adc_active ? 0 : 1);
    }
}

static uint16_t tsc2007_conversion(IMX6XDJTSC2007State *s, uint8_t command)
{
    if (!s->contact) {
        return 0;
    }

    switch (command) {
    case TSC2007_CMD_X:
        /* A resistive ADC has quantization noise.  Avoid an unrealistically
         * constant contact: Pioneer's driver only reports changed samples,
         * while RBP discards the first down sample as a debounce step. */
        return s->raw_x < TSC2007_ADC_MAX - 1 ?
               s->raw_x + s->sample_phase : s->raw_x - s->sample_phase;
    case TSC2007_CMD_Y:
        s->sample_phase = !s->sample_phase;
        return s->raw_y;
    /* z2-z1=128 gives valid, sub-3300 resistance over the full ADC range
     * with the original board's x_plate_ohms=4005. */
    case TSC2007_CMD_Z1:
        return 1024;
    case TSC2007_CMD_Z2:
        return 1152;
    default:
        return 0;
    }
}

static int tsc2007_event(I2CSlave *slave, enum i2c_event event)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(slave);

    switch (event) {
    case I2C_START_SEND:
        s->response_index = 0;
        break;
    case I2C_START_RECV:
        /* Repeated-start read follows the command write. */
        s->response_index = 0;
        break;
    case I2C_FINISH:
    case I2C_NACK:
    case I2C_START_SEND_ASYNC:
        break;
    }
    return 0;
}

static int tsc2007_send(I2CSlave *slave, uint8_t value)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(slave);

    s->command = value;
    s->response_index = 0;
    s->conversion = tsc2007_conversion(s, value);
    s->adc_active = value != TSC2007_CMD_PWRDOWN;
    if (value == TSC2007_CMD_PWRDOWN) {
        s->adc_active = false;
    }
    imx6_xdj_tsc2007_drive_penirq(s);
    return 0;
}

static uint8_t tsc2007_recv(I2CSlave *slave)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(slave);
    uint8_t value;

    /* Pioneer: swab16(i2c_smbus_read_word_data(...)) >> 4. */
    if (s->response_index++ == 0) {
        value = s->conversion >> 4;
    } else {
        value = (s->conversion & 0x0f) << 4;
    }
    return value;
}

static void tsc2007_input_event(DeviceState *dev, QemuConsole *src,
                                QemuInputEvent *evt)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(dev);

    switch (evt->type) {
    case INPUT_EVENT_KIND_ABS:
        if (evt->abs.axis == INPUT_AXIS_X) {
            /* RBP's factory transform reverses the ADC X axis. */
            s->raw_x = tsc2007_scale_axis(INPUT_EVENT_ABS_MAX - evt->abs.value);
            s->have_x = true;
        } else if (evt->abs.axis == INPUT_AXIS_Y) {
            s->raw_y = tsc2007_scale_axis(evt->abs.value);
            s->have_y = true;
        }
        break;
    case INPUT_EVENT_KIND_BTN:
        if (evt->btn.button == INPUT_BUTTON_LEFT) {
            s->button_down = evt->btn.down;
        }
        break;
    default:
        break;
    }
}

static void tsc2007_input_sync(DeviceState *dev)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(dev);

    /* Cocoa queues axes before mouseDown, so never create a synthetic (0,0)
     * touch when only one axis has arrived. */
    s->contact = s->button_down && s->have_x && s->have_y;
    imx6_xdj_tsc2007_drive_penirq(s);
}

static const QemuInputHandler tsc2007_input_handler = {
    .name = "XDJ-XZ TSC2007 touchscreen",
    .mask = INPUT_EVENT_MASK_BTN | INPUT_EVENT_MASK_ABS,
    .event = tsc2007_input_event,
    .sync = tsc2007_input_sync,
};

static void tsc2007_reset(DeviceState *dev)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(dev);

    s->command = TSC2007_CMD_PWRDOWN;
    s->response_index = 0;
    s->conversion = 0;
    s->button_down = false;
    s->contact = false;
    s->adc_active = false;
    s->sample_phase = false;
    imx6_xdj_tsc2007_drive_penirq(s);
}

static void tsc2007_realize(DeviceState *dev, Error **errp)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(dev);

    s->input = qemu_input_handler_register(dev, &tsc2007_input_handler);
}

static void tsc2007_unrealize(DeviceState *dev)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(dev);

    s->button_down = false;
    s->contact = false;
    imx6_xdj_tsc2007_drive_penirq(s);
    if (s->input) {
        qemu_input_handler_unregister(s->input);
        s->input = NULL;
    }
}

static void tsc2007_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *sc = I2C_SLAVE_CLASS(klass);

    dc->realize = tsc2007_realize;
    dc->unrealize = tsc2007_unrealize;
    device_class_set_legacy_reset(dc, tsc2007_reset);
    dc->desc = "Opt-in XDJ-XZ TSC2007 touchscreen converter";
    sc->event = tsc2007_event;
    sc->send = tsc2007_send;
    sc->recv = tsc2007_recv;
}

static void tsc2007_init(Object *obj)
{
    IMX6XDJTSC2007State *s = IMX6_XDJ_TSC2007(obj);

    qdev_init_gpio_out_named(DEVICE(s), &s->penirq, "penirq", 1);
}

static const TypeInfo tsc2007_info = {
    .name = TYPE_IMX6_XDJ_TSC2007,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(IMX6XDJTSC2007State),
    .instance_init = tsc2007_init,
    .class_init = tsc2007_class_init,
};

static void tsc2007_register_types(void)
{
    type_register_static(&tsc2007_info);
}

type_init(tsc2007_register_types)
