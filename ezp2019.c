#include "ezp2019.h"
#include "ezp2019_chips.h"

#include <libusb-1.0/libusb.h>

#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>


#define EZP2019_VID          0x1fc8
#define EZP2019_PID          0x310b
#define EZP2019_PLUS_PID     0x310c
#define EZP2023_PLUS_PID     0x310d
#define EZP2019_MANUFACTURER "www.zhifengsoft.com"

static const uint16_t ezp2019_pids[] = {
    EZP2019_PID,
    EZP2019_PLUS_PID,
    EZP2023_PLUS_PID,
};

static bool ezp2019_pid_supported(uint16_t pid)
{
    for (size_t i = 0; i < sizeof(ezp2019_pids) / sizeof(ezp2019_pids[0]); i++)
    {
        if (ezp2019_pids[i] == pid)
        {
            return true;
        }
    }
    return false;
}

/* Open the first connected EZP2019/EZP2019+/EZP2023+ device, reporting permission errors. */
static libusb_device_handle *ezp2019_open_device(libusb_context *handle, bool *permission_denied)
{
    if (permission_denied)
    {
        *permission_denied = false;
    }

    libusb_device **list = NULL;
    ssize_t count = libusb_get_device_list(handle, &list);
    if (count < 0 || !list)
    {
        return NULL;
    }

    libusb_device_handle *result = NULL;
    for (ssize_t i = 0; i < count; i++)
    {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != 0)
        {
            continue;
        }
        if (desc.idVendor != EZP2019_VID || !ezp2019_pid_supported(desc.idProduct))
        {
            continue;
        }

        libusb_device_handle *dev = NULL;
        int res = libusb_open(list[i], &dev);
        if (res == LIBUSB_ERROR_ACCESS)
        {
            if (permission_denied)
            {
                *permission_denied = true;
            }
            continue;
        }
        if (res != 0 || !dev)
        {
            continue;
        }

        if (desc.iManufacturer != 0)
        {
            unsigned char manuf[256] = {0};
            int len = libusb_get_string_descriptor_ascii(dev, desc.iManufacturer, manuf, sizeof(manuf));
            if (len > 0 && strcmp((const char *)manuf, EZP2019_MANUFACTURER) != 0)
            {
                libusb_close(dev);
                continue;
            }
        }

        result = dev;
        break;
    }

    libusb_free_device_list(list, 1);
    return result;
}

#define EZP2019_PACKET_SIZE 0x40
#define EZP2019_READ_SIZE 256

#define EP_WINUSB_IN        (2 | LIBUSB_ENDPOINT_IN)
#define EP_WINUSB_DATA_OUT  (1 | LIBUSB_ENDPOINT_OUT)
#define EP_WINUSB_CMD_OUT   (2 | LIBUSB_ENDPOINT_OUT)

#define EP_WINUSB_DEV_IN        (5 | LIBUSB_ENDPOINT_IN)
#define EP_WINUSB_DEV_DATA_OUT  (5 | LIBUSB_ENDPOINT_OUT)
#define EP_WINUSB_DEV_CMD_OUT   (4 | LIBUSB_ENDPOINT_OUT)

typedef struct {
    libusb_device_handle *handle;
    uint8_t ep_in;
    uint8_t ep_data_out;
    uint8_t ep_cmd_out;
    bool needs_bswap;
} ezp2019_dev_t;

static void ezp2019_detect_endpoints(ezp2019_dev_t *dev)
{
    dev->ep_in = EP_WINUSB_IN;
    dev->ep_data_out = EP_WINUSB_DATA_OUT;
    dev->ep_cmd_out = EP_WINUSB_CMD_OUT;
    dev->needs_bswap = true;

    struct libusb_device_descriptor desc;
    if (libusb_get_device_descriptor(libusb_get_device(dev->handle), &desc) != 0 || desc.iProduct == 0)
    {
        return;
    }

    unsigned char product[256] = {0};
    int len = libusb_get_string_descriptor_ascii(dev->handle, desc.iProduct, product, sizeof(product));
    if (len > 0 && strcmp((const char *)product, "WinUSBComm Device") == 0)
    {
        dev->ep_in = EP_WINUSB_DEV_IN;
        dev->ep_data_out = EP_WINUSB_DEV_DATA_OUT;
        dev->ep_cmd_out = EP_WINUSB_DEV_CMD_OUT;
        dev->needs_bswap = false;
    }
}

static inline void put_u16(uint8_t *dst, uint16_t val, bool be)
{
    if (be)
    {
        dst[0] = (uint8_t)((val >> 8) & 0xFF);
        dst[1] = (uint8_t)(val & 0xFF);
    }
    else
    {
        dst[0] = (uint8_t)(val & 0xFF);
        dst[1] = (uint8_t)((val >> 8) & 0xFF);
    }
}

static inline void put_u32(uint8_t *dst, uint32_t val, bool be)
{
    if (be)
    {
        dst[0] = (uint8_t)((val >> 24) & 0xFF);
        dst[1] = (uint8_t)((val >> 16) & 0xFF);
        dst[2] = (uint8_t)((val >> 8) & 0xFF);
        dst[3] = (uint8_t)(val & 0xFF);
    }
    else
    {
        dst[0] = (uint8_t)(val & 0xFF);
        dst[1] = (uint8_t)((val >> 8) & 0xFF);
        dst[2] = (uint8_t)((val >> 16) & 0xFF);
        dst[3] = (uint8_t)((val >> 24) & 0xFF);
    }
}



static const Chip *ezp2019_find_ic_by_id(uint32_t chip_id)
{
    if (chip_id == 0 || chip_id == EZP2019_INVALID_CHIP_ID)
    {
        return NULL;
    }

    for (size_t i = 0; i < ezp2019_num_chips; i++)
    {
        if (ezp2019_chips[i].chip_id == chip_id)
        {
            return &ezp2019_chips[i];
        }
    }

    return NULL;
}

struct ezp2019_context {
    libusb_context *usb_ctx;
    ezp2019_speed_t speed;
};

_Static_assert(EZP2019_SPEED_12MHZ  == EZP_SPEED_12MHZ,  "Speed enum mismatch");
_Static_assert(EZP2019_SPEED_6MHZ   == EZP_SPEED_6MHZ,   "Speed enum mismatch");
_Static_assert(EZP2019_SPEED_3MHZ   == EZP_SPEED_3MHZ,   "Speed enum mismatch");
_Static_assert(EZP2019_SPEED_1_5MHZ == EZP_SPEED_1_5MHZ, "Speed enum mismatch");
_Static_assert(EZP2019_SPEED_750KHZ == EZP_SPEED_750KHZ, "Speed enum mismatch");
_Static_assert(EZP2019_SPEED_375KHZ == EZP_SPEED_375KHZ, "Speed enum mismatch");

static void prepare_command_packet(uint8_t packet[EZP2019_PACKET_SIZE], uint8_t command_id, const Chip *chip, uint8_t speed, bool needs_bswap)
{
    memset(packet, 0, EZP2019_PACKET_SIZE);
    packet[1] = command_id;

    if (chip)
    {
        uint8_t proto = chip->proto_enum_cfg & 0xFF;
        uint8_t voltage_flag = (chip->flags >> 24) & 0xFF;

        packet[2] = proto;
        packet[3] = (chip->proto_enum_cfg >> 8) & 0xFF;

        put_u16(&packet[4], chip->pagesize, needs_bswap);
        put_u16(&packet[6], chip->timing_delay, needs_bswap);
        put_u32(&packet[8], chip->size, needs_bswap);
        put_u32(&packet[12], chip->chip_id, needs_bswap);

        if (command_id == EZP_CMD_CONNECT || proto == EZP_PROTO_SPI_FLASH)
        {
            packet[16] = speed;
        }
        else if (proto == EZP_PROTO_25_EEPROM)
        {
            packet[16] = (uint8_t)((speed << 4) + voltage_flag);
        }
        else
        {
            packet[16] = voltage_flag;
        }

        packet[28] = voltage_flag;
    }
    else if (command_id == EZP_CMD_CONNECT)
    {
        packet[16] = speed;
    }
}


static int ezp2019_send_command(const ezp2019_dev_t *dev, const uint8_t command[EZP2019_PACKET_SIZE], uint8_t result[EZP2019_PACKET_SIZE])
{
    int sent = 0;
    int res = 0;
    int received = 0;

    res = libusb_bulk_transfer(dev->handle, dev->ep_cmd_out, (unsigned char *)(uintptr_t)command, EZP2019_PACKET_SIZE, &sent, 5000);
    if (res || sent != EZP2019_PACKET_SIZE)
    {
        return EZP2019_LIBUSB_ERROR;
    }

    if (result != NULL)
    {
        usleep(50000);
        res = libusb_bulk_transfer(dev->handle, dev->ep_in, result, EZP2019_PACKET_SIZE, &received, 5000);
        if (res || received != EZP2019_PACKET_SIZE)
        {
            return EZP2019_LIBUSB_ERROR;
        }
    }

    return 0;
}

static int ezp2019_trigger_transfer(const ezp2019_dev_t *dev, uint32_t address, bool read_mode)
{
    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };
    uint8_t result[EZP2019_PACKET_SIZE] = {0, };
    cmd_packet[1] = 0x05;

    put_u32(&cmd_packet[8], address, dev->needs_bswap);

    return ezp2019_send_command(dev, cmd_packet, read_mode ? result : NULL);
}

static int ezp2019_setup_operation(const ezp2019_dev_t *dev, const Chip *chip, uint8_t speed)
{
    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };
    uint8_t tmp[EZP2019_PACKET_SIZE] = {0, };

    prepare_command_packet(cmd_packet, EZP_CMD_READ_SPI, chip, speed, dev->needs_bswap);
    return ezp2019_send_command(dev, cmd_packet, tmp);
}

static int ezp2019_enter_4byte_mode(const ezp2019_dev_t *dev)
{
    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };
    uint8_t result[EZP2019_PACKET_SIZE] = {0, };

    cmd_packet[0] = 0x00;
    cmd_packet[1] = 0x0B;
    cmd_packet[2] = 0x03;
    cmd_packet[3] = 0x01;
    cmd_packet[4] = 0xB7;

    return ezp2019_send_command(dev, cmd_packet, result);
}

static int ezp2019_reset_device(const ezp2019_dev_t *dev)
{
    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };
    cmd_packet[0] = 0x01;
    cmd_packet[1] = 0x08;
    return ezp2019_send_command(dev, cmd_packet, NULL);
}


static int ezp2019_wait_ready(const ezp2019_dev_t *dev, const Chip *chip, const volatile bool *abort)
{
    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };
    int retries = chip->timing_delay ? chip->timing_delay : 100;

    cmd_packet[1] = EZP_CMD_STATUS;

    while (retries-- > 0)
    {
        usleep(50000);

        uint8_t result[EZP2019_PACKET_SIZE];
        memset(result, 0xFF, sizeof(result));

        if (abort && *abort)
        {
            return EZP2019_ABORTED;
        }

        int res = ezp2019_send_command(dev, cmd_packet, result);
        if (res == 0 && (result[0] & 0x01) == 0)
        {
            return EZP2019_NO_ERROR;
        }
    }
    return EZP2019_COMMAND_ERROR;
}

int ezp2019_init(ezp2019 *handle)
{
    if (handle == NULL)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    struct ezp2019_context *ctx = calloc(1, sizeof(*ctx));
    if (!ctx)
    {
        return EZP2019_OUT_OF_MEMORY;
    }

    int res = libusb_init(&ctx->usb_ctx);
    if (res)
    {
        free(ctx);
        return EZP2019_LIBUSB_ERROR;
    }

    ctx->speed = EZP2019_SPEED_12MHZ;
    *handle = ctx;

    return EZP2019_NO_ERROR;
}

int ezp2019_exit(ezp2019 handle)
{
    if (handle == NULL)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    libusb_exit(handle->usb_ctx);
    free(handle);

    return EZP2019_NO_ERROR;
}

int ezp2019_set_speed(ezp2019 handle, ezp2019_speed_t speed)
{
    if (handle == NULL || (unsigned int)speed > (unsigned int)EZP2019_SPEED_375KHZ)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    handle->speed = speed;
    return EZP2019_NO_ERROR;
}

int ezp2019_get_speed(ezp2019 handle, ezp2019_speed_t *speed)
{
    if (handle == NULL || speed == NULL)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    *speed = handle->speed;
    return EZP2019_NO_ERROR;
}

const char *ezp2019_speed_string(ezp2019_speed_t speed)
{
    switch (speed)
    {
        case EZP2019_SPEED_12MHZ:  return "12 MHz";
        case EZP2019_SPEED_6MHZ:   return "6 MHz";
        case EZP2019_SPEED_3MHZ:   return "3 MHz";
        case EZP2019_SPEED_1_5MHZ: return "1.5 MHz";
        case EZP2019_SPEED_750KHZ: return "750 kHz";
        case EZP2019_SPEED_375KHZ: return "375 kHz";
        default:                   return "Unknown speed";
    }
}

int ezp2019_is_connected(ezp2019 handle, bool *connected)
{
    libusb_device_handle *dev = NULL;

    bool permission_denied = false;

    if (handle == NULL || connected == NULL)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    dev = ezp2019_open_device(handle->usb_ctx, &permission_denied);
    if (dev)
    {
        libusb_close(dev); dev = NULL;

        *connected = true;
    }
    else if (permission_denied)
    {
        *connected = true;
    }
    else
    {
        *connected = false;
    }

    return EZP2019_NO_ERROR;
}

static int ezp2019_open_claimed(ezp2019 handle, ezp2019_dev_t *dev)
{
    bool permission_denied = false;
    memset(dev, 0, sizeof(*dev));
    dev->handle = ezp2019_open_device(handle->usb_ctx, &permission_denied);
    if (!dev->handle)
    {
        return permission_denied ? EZP2019_LIBUSB_PERMISSION_DENIED : EZP2019_NOT_CONNECTED;
    }

    libusb_set_auto_detach_kernel_driver(dev->handle, 1);
    ezp2019_detect_endpoints(dev);

    int res = libusb_claim_interface(dev->handle, 0);
    if (res)
    {
        libusb_close(dev->handle);
        dev->handle = NULL;
        return EZP2019_LIBUSB_ERROR;
    }

    return EZP2019_NO_ERROR;
}

int ezp2019_connected_ic(ezp2019 handle, uint32_t *chip_id)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    uint8_t data[EZP2019_PACKET_SIZE] = {0, };
    int res = 0;

    if (chip_id)
    {
        *chip_id = EZP2019_INVALID_CHIP_ID;
    }

    if (handle == NULL)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR)
    {
        return ret;
    }

    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };
    prepare_command_packet(cmd_packet, EZP_CMD_CONNECT, NULL, (uint8_t)handle->speed, dev.needs_bswap);

    // Issue Connect command twice: the first time to initialize/wake the SPI lines,
    // and the second time to read the stable JEDEC ID.
    uint8_t dummy_data[EZP2019_PACKET_SIZE] = {0, };
    res = ezp2019_send_command(&dev, cmd_packet, dummy_data);
    if (res)
    {
        ret = res;
        goto release;
    }

    usleep(50000);

    res = ezp2019_send_command(&dev, cmd_packet, data);
    if (res)
    {
        ret = res;
        goto release;
    }

    if (data[0] == 1)
    {
        uint32_t detected_id = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | (uint32_t)data[3];
        if (detected_id == 0 || detected_id == 0x00FFFFFF)
        {
            ret = EZP2019_NO_CHIP;
        }
        else if (chip_id)
        {
            *chip_id = detected_id;
        }
    }
    else if (data[0] == 2 || data[0] == 3)
    {
        ret = EZP2019_NOT_IMPLEMENTED;
    }
    else
    {
        ret = EZP2019_NO_CHIP;
    }

release:
    ezp2019_reset_device(&dev);

    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    return ret;
}

int ezp2019_reset_ic(ezp2019 handle)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    int res = 0;

    if (handle == NULL)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR)
    {
        return ret;
    }

    res = ezp2019_reset_device(&dev);
    if (res)
    {
        ret = res;
        goto release;
    }

release:
    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    return ret;
}

static int ezp2019_ascii_casecmp(const char *a, const char *b)
{
    while (*a && *b)
    {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return (int)ca - (int)cb;
    }
    unsigned char ca = (unsigned char)*a;
    unsigned char cb = (unsigned char)*b;
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
    return (int)ca - (int)cb;
}

static int ezp2019_check_chip_present(ezp2019 handle, const Chip *chip)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    uint8_t dummy_data[EZP2019_PACKET_SIZE] = {0, };
    uint8_t data[EZP2019_PACKET_SIZE] = {0, };
    uint8_t cmd_packet[EZP2019_PACKET_SIZE] = {0, };

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR)
    {
        return ret;
    }

    prepare_command_packet(cmd_packet, EZP_CMD_CONNECT, chip, (uint8_t)handle->speed, dev.needs_bswap);

    int res = ezp2019_send_command(&dev, cmd_packet, dummy_data);
    if (res)
    {
        ret = res;
        goto release;
    }

    usleep(50000);

    res = ezp2019_send_command(&dev, cmd_packet, data);
    if (res)
    {
        ret = res;
        goto release;
    }

    if (data[0] == 0)
    {
        ret = EZP2019_NO_CHIP;
    }
    else if (data[0] == 1)
    {
        uint32_t detected_id = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | (uint32_t)data[3];
        if (detected_id == 0 || detected_id == 0x00FFFFFF)
        {
            ret = EZP2019_NO_CHIP;
        }
    }

release:
    ezp2019_reset_device(&dev);

    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    return ret;
}

static int ezp2019_resolve_target_chip(ezp2019 handle, size_t chip_index, const Chip **out_chip)
{
    if (chip_index == EZP2019_INVALID_CHIP_INDEX)
    {
        uint32_t chip_id = 0;
        int res = ezp2019_connected_ic(handle, &chip_id);
        if (res != EZP2019_NO_ERROR)
        {
            return res;
        }

        const Chip *chip = ezp2019_find_ic_by_id(chip_id);
        if (!chip)
        {
            return EZP2019_UNKNOWN_CHIP;
        }

        *out_chip = chip;
        return EZP2019_NO_ERROR;
    }

    if (chip_index >= ezp2019_num_chips)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    const Chip *chip = &ezp2019_chips[chip_index];
    uint8_t proto = chip->proto_enum_cfg & 0xFF;

    /* EZP2019+ / EZP2023+ skip 0x09 ConnectIC probing for 25_EEPROM / 95_EEPROM (proto >= 3). */
    if (proto < EZP_PROTO_25_EEPROM)
    {
        int res = ezp2019_check_chip_present(handle, chip);
        if (res != EZP2019_NO_ERROR)
        {
            return res;
        }
    }

    *out_chip = chip;
    return EZP2019_NO_ERROR;
}

int ezp2019_read_chip(ezp2019 handle, size_t chip_index, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    const Chip *chip = NULL;
    int res = 0;

    if (handle == NULL || fd < 0)
    {
        return EZP2019_INVALID_ARGUMENT;
    }

    res = ezp2019_resolve_target_chip(handle, chip_index, &chip);
    if (res)
    {
        return res;
    }

    size_t size = chip->size;

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR)
    {
        return ret;
    }

    ezp2019_reset_device(&dev);
    usleep(100000);

    res = ezp2019_setup_operation(&dev, chip, (uint8_t)handle->speed);
    if (res)
    {
        ret = res;
        goto release;
    }

    if (size > 0x1000000)
    {
        res = ezp2019_enter_4byte_mode(&dev);
        if (res) { ret = res; goto release; }
    }

    res = ezp2019_trigger_transfer(&dev, 0, true);
    if (res)
    {
        ret = res;
        goto release;
    }

    size_t pagesize = chip->pagesize ? chip->pagesize : EZP2019_READ_SIZE;
    size_t read_chunk = (pagesize < EZP2019_PACKET_SIZE) ? EZP2019_PACKET_SIZE : pagesize;
    size_t chunk_buf_size = ((read_chunk > 4096 ? read_chunk : 4096) + (EZP2019_PACKET_SIZE - 1)) & ~(size_t)(EZP2019_PACKET_SIZE - 1);
    uint8_t *data = malloc(chunk_buf_size);
    if (!data) { ret = EZP2019_OUT_OF_MEMORY; goto release; }

    for (size_t offset = 0; offset < size; )
    {
        if (abort && *abort)
        {
            ret = EZP2019_ABORTED;
            free(data);
            goto release;
        }

        memset(data, 0, chunk_buf_size);
        int readed = 0;
        size_t remaining = size - offset;
        size_t chunk = (remaining < read_chunk) ? remaining : read_chunk;
        size_t transfer_size = (chunk < EZP2019_PACKET_SIZE)
            ? EZP2019_PACKET_SIZE
            : ((chunk + (EZP2019_PACKET_SIZE - 1)) & ~(size_t)(EZP2019_PACKET_SIZE - 1));

        if (callback)
        {
            callback(offset, size, context);
        }

        res = libusb_bulk_transfer(dev.handle, dev.ep_in, data, (int)transfer_size, &readed, 5000);
        if (res)
        {
            ret = EZP2019_LIBUSB_ERROR;
            free(data);
            goto release;
        }

        if (readed <= 0)
        {
            ret = EZP2019_LIBUSB_ERROR;
            free(data);
            goto release;
        }

        size_t bytes_to_write = ((size_t)readed < remaining) ? (size_t)readed : remaining;
        size_t written_total = 0;
        while (written_total < bytes_to_write)
        {
            ssize_t w = write(fd, data + written_total, bytes_to_write - written_total);
            if (w < 0)
            {
                if (errno == EINTR)
                {
                    if (abort && *abort)
                    {
                        ret = EZP2019_ABORTED;
                        free(data);
                        goto release;
                    }
                    continue;
                }
                ret = EZP2019_IO_ERROR;
                free(data);
                goto release;
            }
            if (w == 0)
            {
                errno = EIO;
                ret = EZP2019_IO_ERROR;
                free(data);
                goto release;
            }
            written_total += (size_t)w;
        }

        offset += bytes_to_write;
    }
    free(data);

release:
    ;
    int saved_errno = (ret == EZP2019_IO_ERROR || ret == EZP2019_OUT_OF_MEMORY) ? errno : 0;

    ezp2019_reset_device(&dev);

    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    if (saved_errno != 0)
    {
        errno = saved_errno;
    }
    return ret;
}

int ezp2019_read_ic(ezp2019 handle, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort)
{
    return ezp2019_read_chip(handle, EZP2019_INVALID_CHIP_INDEX, fd, callback, context, abort);
}

int ezp2019_write_chip(ezp2019 handle, size_t chip_index, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    const Chip *chip = NULL;
    int res = 0;

    if (handle == NULL || fd < 0) return EZP2019_INVALID_ARGUMENT;

    res = ezp2019_resolve_target_chip(handle, chip_index, &chip);
    if (res) return res;

    size_t size = chip->size;

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR) return ret;

    ezp2019_reset_device(&dev);
    usleep(100000);

    res = ezp2019_setup_operation(&dev, chip, (uint8_t)handle->speed);
    if (res) { ret = res; goto release; }

    if (size > 0x1000000)
    {
        res = ezp2019_enter_4byte_mode(&dev);
        if (res) { ret = res; goto release; }
    }

    res = ezp2019_trigger_transfer(&dev, 0, false);
    if (res) { ret = res; goto release; }

    size_t pagesize = chip->pagesize ? chip->pagesize : EZP2019_READ_SIZE;
    size_t write_chunk = (pagesize < 0x40) ? 0x40 : pagesize;
    size_t chunk_buf_size = write_chunk > 4096 ? write_chunk : 4096;
    uint8_t *data = malloc(chunk_buf_size);
    if (!data) { ret = EZP2019_OUT_OF_MEMORY; goto release; }

    for (size_t offset = 0; offset < size; offset += write_chunk)
    {
        if (abort && *abort) { ret = EZP2019_ABORTED; free(data); goto release; }
        
        memset(data, 0xFF, chunk_buf_size);
        size_t file_wanted = (size - offset < write_chunk) ? (size - offset) : write_chunk;
        size_t read_total = 0;
        while (read_total < file_wanted)
        {
            ssize_t n = read(fd, data + read_total, file_wanted - read_total);
            if (n < 0)
            {
                if (errno == EINTR)
                {
                    if (abort && *abort) { ret = EZP2019_ABORTED; free(data); goto release; }
                    continue;
                }
                ret = EZP2019_IO_ERROR;
                free(data);
                goto release;
            }
            if (n == 0) break;
            read_total += (size_t)n;
        }
        
        int written = 0;
        res = libusb_bulk_transfer(dev.handle, dev.ep_data_out, data, (int)write_chunk, &written, 5000);
        if (res) { ret = EZP2019_LIBUSB_ERROR; free(data); goto release; }
        size_t progress = offset + (size_t)written;
        if (progress > size) progress = size;
        if (callback) callback(progress, size, context);
    }
    free(data);

    if ((chip->proto_enum_cfg & 0xFF) == EZP_PROTO_24_EEPROM)
    {
        usleep(100000);
    }

release:
    ;
    int saved_errno = (ret == EZP2019_IO_ERROR || ret == EZP2019_OUT_OF_MEMORY) ? errno : 0;

    ezp2019_reset_device(&dev);

    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    if (saved_errno != 0)
    {
        errno = saved_errno;
    }
    return ret;
}

int ezp2019_write_ic(ezp2019 handle, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort)
{
    return ezp2019_write_chip(handle, EZP2019_INVALID_CHIP_INDEX, fd, callback, context, abort);
}

int ezp2019_verify_chip(ezp2019 handle, size_t chip_index, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort, bool *is_matched)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    const Chip *chip = NULL;
    int res = 0;

    if (handle == NULL || fd < 0 || is_matched == NULL) return EZP2019_INVALID_ARGUMENT;

    *is_matched = true;

    res = ezp2019_resolve_target_chip(handle, chip_index, &chip);
    if (res) return res;

    size_t size = chip->size;

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR) return ret;

    ezp2019_reset_device(&dev);
    usleep(100000);

    res = ezp2019_setup_operation(&dev, chip, (uint8_t)handle->speed);
    if (res) { ret = res; goto release; }

    if (size > 0x1000000)
    {
        res = ezp2019_enter_4byte_mode(&dev);
        if (res) { ret = res; goto release; }
    }

    res = ezp2019_trigger_transfer(&dev, 0, true);
    if (res) { ret = res; goto release; }

    size_t pagesize = chip->pagesize ? chip->pagesize : EZP2019_READ_SIZE;
    size_t read_chunk = (pagesize < EZP2019_PACKET_SIZE) ? EZP2019_PACKET_SIZE : pagesize;
    size_t chunk_buf_size = ((read_chunk > 4096 ? read_chunk : 4096) + (EZP2019_PACKET_SIZE - 1)) & ~(size_t)(EZP2019_PACKET_SIZE - 1);
    uint8_t *ic_data = malloc(chunk_buf_size);
    uint8_t *file_data = malloc(chunk_buf_size);
    if (!ic_data || !file_data) { free(ic_data); free(file_data); ret = EZP2019_OUT_OF_MEMORY; goto release; }

    for (size_t offset = 0; offset < size; )
    {
        if (abort && *abort) { ret = EZP2019_ABORTED; free(ic_data); free(file_data); goto release; }
        
        memset(ic_data, 0, chunk_buf_size);
        memset(file_data, 0xFF, chunk_buf_size);
        int readed = 0;
        size_t remaining = size - offset;
        size_t chunk = (remaining < read_chunk) ? remaining : read_chunk;
        size_t transfer_size = (chunk < EZP2019_PACKET_SIZE)
            ? EZP2019_PACKET_SIZE
            : ((chunk + (EZP2019_PACKET_SIZE - 1)) & ~(size_t)(EZP2019_PACKET_SIZE - 1));
        
        res = libusb_bulk_transfer(dev.handle, dev.ep_in, ic_data, (int)transfer_size, &readed, 5000);
        if (res || readed <= 0) { ret = EZP2019_LIBUSB_ERROR; free(ic_data); free(file_data); goto release; }
        
        size_t valid = ((size_t)readed < remaining) ? (size_t)readed : remaining;
        size_t read_total = 0;
        while (read_total < valid)
        {
            ssize_t n = read(fd, file_data + read_total, valid - read_total);
            if (n < 0)
            {
                if (errno == EINTR)
                {
                    if (abort && *abort) { ret = EZP2019_ABORTED; free(ic_data); free(file_data); goto release; }
                    continue;
                }
                ret = EZP2019_IO_ERROR;
                free(ic_data);
                free(file_data);
                goto release;
            }
            if (n == 0) break;
            read_total += (size_t)n;
        }

        if (memcmp(ic_data, file_data, valid) != 0)
        {
            *is_matched = false;
        }

        offset += valid;
        if (callback) callback(offset, size, context);
    }
    free(ic_data);
    free(file_data);

release:
    ;
    int saved_errno = (ret == EZP2019_IO_ERROR || ret == EZP2019_OUT_OF_MEMORY) ? errno : 0;

    ezp2019_reset_device(&dev);

    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    if (saved_errno != 0)
    {
        errno = saved_errno;
    }
    return ret;
}

int ezp2019_verify_ic(ezp2019 handle, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort, bool *is_matched)
{
    return ezp2019_verify_chip(handle, EZP2019_INVALID_CHIP_INDEX, fd, callback, context, abort, is_matched);
}

int ezp2019_erase_chip(ezp2019 handle, size_t chip_index, const volatile bool *abort)
{
    int ret = EZP2019_NO_ERROR;
    ezp2019_dev_t dev = {0};
    const Chip *chip = NULL;
    int res = 0;

    if (handle == NULL) return EZP2019_INVALID_ARGUMENT;

    res = ezp2019_resolve_target_chip(handle, chip_index, &chip);
    if (res) return res;

    ret = ezp2019_open_claimed(handle, &dev);
    if (ret != EZP2019_NO_ERROR) return ret;

    ezp2019_reset_device(&dev);
    usleep(100000);

    res = ezp2019_setup_operation(&dev, chip, (uint8_t)handle->speed);
    if (res) { ret = res; goto release; }

    uint8_t proto = chip->proto_enum_cfg & 0xFF;
    uint8_t erase_packet[EZP2019_PACKET_SIZE] = {0, };
    erase_packet[0] = 0x01;
    erase_packet[1] = 0x02;

    if (proto == EZP_PROTO_SPI_FLASH)
    {
        put_u16(&erase_packet[0x1A], 0x8000, dev.needs_bswap);
        res = ezp2019_send_command(&dev, erase_packet, NULL);
        if (res) { ret = res; goto release; }

        ret = ezp2019_wait_ready(&dev, chip, abort);
    }
    else if (proto == EZP_PROTO_24_EEPROM || proto == EZP_PROTO_25_EEPROM || proto == EZP_PROTO_95_EEPROM)
    {
        size_t step = chip->pagesize ? chip->pagesize : EZP2019_READ_SIZE;
        for (uint32_t addr = 0; addr < chip->size; addr += (uint32_t)step)
        {
            if (abort && *abort)
            {
                ret = EZP2019_ABORTED;
                goto release;
            }
            put_u16(&erase_packet[0x1A], (uint16_t)addr, dev.needs_bswap);
            res = ezp2019_send_command(&dev, erase_packet, NULL);
            if (res) { ret = res; goto release; }
        }
    }
    else if (proto == EZP_PROTO_93_EEPROM)
    {
        put_u16(&erase_packet[0x1A], chip->timing_delay, dev.needs_bswap);
        res = ezp2019_send_command(&dev, erase_packet, NULL);
        if (res) { ret = res; goto release; }
    }
    else
    {
        ret = EZP2019_NOT_IMPLEMENTED;
    }

release:
    ezp2019_reset_device(&dev);

    res = libusb_release_interface(dev.handle, 0);
    if (res && ret == EZP2019_NO_ERROR)
    {
        ret = EZP2019_LIBUSB_ERROR;
    }

    libusb_close(dev.handle);
    return ret;
}

int ezp2019_erase_ic(ezp2019 handle, const volatile bool *abort)
{
    return ezp2019_erase_chip(handle, EZP2019_INVALID_CHIP_INDEX, abort);
}

const char *ezp2019_error_string(int error)
{
    switch (error)
    {
        case EZP2019_NO_ERROR: return "No error";
        case EZP2019_INVALID_ARGUMENT: return "Invalid argument";
        case EZP2019_NOT_CONNECTED: return "Not connected";
        case EZP2019_LIBUSB_PERMISSION_DENIED: return "Permission denied";
        case EZP2019_LIBUSB_ERROR: return "Libusb error";
        case EZP2019_COMMAND_ERROR: return "Command error";
        case EZP2019_ABORTED: return "Aborted";
        case EZP2019_NOT_IMPLEMENTED: return "Not implemented";
        case EZP2019_NO_CHIP: return "No chip detected";
        case EZP2019_UNKNOWN_CHIP: return "Unknown chip";
        case EZP2019_IO_ERROR: return "I/O error";
        case EZP2019_OUT_OF_MEMORY: return "Out of memory";
        default: return "Unknown error";
    }
}

size_t ezp2019_get_num_chips(void)
{
    return ezp2019_num_chips;
}

size_t ezp2019_find_chip_index(const char *chip_type, const char *manufacturer, const char *chip_name)
{
    if (!chip_name || !chip_name[0])
    {
        return EZP2019_INVALID_CHIP_INDEX;
    }

    for (size_t i = 0; i < ezp2019_num_chips; i++)
    {
        const Chip *chip = &ezp2019_chips[i];
        if (chip_type && chip_type[0] && ezp2019_ascii_casecmp(chip->chip_type, chip_type) != 0)
        {
            continue;
        }
        if (manufacturer && manufacturer[0] && ezp2019_ascii_casecmp(chip->manufacturer, manufacturer) != 0)
        {
            continue;
        }
        if (ezp2019_ascii_casecmp(chip->chip_name, chip_name) == 0)
        {
            return i;
        }
    }

    return EZP2019_INVALID_CHIP_INDEX;
}

uint32_t ezp2019_get_ic_id(size_t index)
{
    if (index >= ezp2019_num_chips) return EZP2019_INVALID_CHIP_ID;
    return ezp2019_chips[index].chip_id;
}

const char *ezp2019_get_chip_type_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->chip_type : NULL;
}

const char *ezp2019_get_manufacturer_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->manufacturer : NULL;
}

const char *ezp2019_get_chip_name_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->chip_name : NULL;
}

uint32_t ezp2019_get_chip_size_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->size : 0;
}

uint16_t ezp2019_get_chip_pagesize_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->pagesize : 0;
}

uint16_t ezp2019_get_chip_protocol_enum_cfg_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->proto_enum_cfg : 0;
}

uint16_t ezp2019_get_chip_timing_delay_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->timing_delay : 0;
}

uint16_t ezp2019_get_chip_timeout_retries_by_id(uint32_t chip_id)
{
    return ezp2019_get_chip_timing_delay_by_id(chip_id);
}

uint32_t ezp2019_get_chip_flags_by_id(uint32_t chip_id)
{
    const Chip *chip = ezp2019_find_ic_by_id(chip_id);
    return chip ? chip->flags : 0;
}

const char *ezp2019_get_chip_type_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return NULL;
    return ezp2019_chips[index].chip_type;
}

const char *ezp2019_get_manufacturer_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return NULL;
    return ezp2019_chips[index].manufacturer;
}

const char *ezp2019_get_chip_name_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return NULL;
    return ezp2019_chips[index].chip_name;
}

uint32_t ezp2019_get_chip_size_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return 0;
    return ezp2019_chips[index].size;
}

uint16_t ezp2019_get_chip_pagesize_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return 0;
    return ezp2019_chips[index].pagesize;
}

uint16_t ezp2019_get_chip_protocol_enum_cfg_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return 0;
    return ezp2019_chips[index].proto_enum_cfg;
}

uint16_t ezp2019_get_chip_timing_delay_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return 0;
    return ezp2019_chips[index].timing_delay;
}

uint32_t ezp2019_get_chip_flags_by_index(size_t index)
{
    if (index >= ezp2019_num_chips) return 0;
    return ezp2019_chips[index].flags;
}
