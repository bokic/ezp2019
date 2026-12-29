#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) || defined(__CYGWIN__)
  #ifdef ezp2019_EXPORTS
    #define EZP2019_API __declspec(dllexport)
  #else
    #define EZP2019_API __declspec(dllimport)
  #endif
#else
  #if __GNUC__ >= 4
    #define EZP2019_API __attribute__ ((visibility ("default")))
  #else
    #define EZP2019_API
  #endif
#endif

typedef void (*ezp2019_callback_t)(size_t processed, size_t total, void *context);

typedef enum {
    EZP2019_NO_ERROR = 0,
    EZP2019_INVALID_ARGUMENT,
    EZP2019_NOT_CONNECTED,
    EZP2019_LIBUSB_PERMISSION_DENIED,
    EZP2019_LIBUSB_ERROR,
    EZP2019_COMMAND_ERROR,
    EZP2019_ABORTED,
    EZP2019_NOT_IMPLEMENTED,
    EZP2019_NO_CHIP,
    EZP2019_UNKNOWN_CHIP,
    EZP2019_IO_ERROR,
    EZP2019_OUT_OF_MEMORY,
} ezp2019_error_t;

#define EZP2019_INVALID_CHIP_ID    UINT32_MAX
#define EZP2019_INVALID_CHIP_INDEX SIZE_MAX

typedef enum {
    EZP2019_SPEED_12MHZ  = 0, /* Supported on EZP2019, EZP2019+, EZP2023+ (default) */
    EZP2019_SPEED_6MHZ   = 1, /* Supported on EZP2019, EZP2019+, EZP2023+ */
    EZP2019_SPEED_3MHZ   = 2, /* Supported on EZP2019, EZP2019+, EZP2023+ */
    EZP2019_SPEED_1_5MHZ = 3, /* Supported on EZP2019+, EZP2023+ */
    EZP2019_SPEED_750KHZ = 4, /* Supported on EZP2019+, EZP2023+ */
    EZP2019_SPEED_375KHZ = 5, /* Supported on EZP2019+, EZP2023+ */
} ezp2019_speed_t;

/* Context & handle definitions */
struct ezp2019_context;
typedef struct ezp2019_context* ezp2019_handle_t;
typedef ezp2019_handle_t ezp2019;

/* Core Library Functions */
EZP2019_API int ezp2019_init(ezp2019_handle_t *handle);
EZP2019_API int ezp2019_exit(ezp2019_handle_t handle);
EZP2019_API int ezp2019_set_speed(ezp2019_handle_t handle, ezp2019_speed_t speed);
EZP2019_API int ezp2019_get_speed(ezp2019_handle_t handle, ezp2019_speed_t *speed);
EZP2019_API const char *ezp2019_speed_string(ezp2019_speed_t speed);
EZP2019_API int ezp2019_is_connected(ezp2019_handle_t handle, bool *connected);
EZP2019_API int ezp2019_connected_ic(ezp2019_handle_t handle, uint32_t *chip_id);
EZP2019_API int ezp2019_reset_ic(ezp2019_handle_t handle);
EZP2019_API int ezp2019_read_ic(ezp2019_handle_t handle, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort_flag);
EZP2019_API int ezp2019_write_ic(ezp2019_handle_t handle, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort_flag);
EZP2019_API int ezp2019_verify_ic(ezp2019_handle_t handle, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort_flag, bool *is_matched);
EZP2019_API int ezp2019_erase_ic(ezp2019_handle_t handle, const volatile bool *abort_flag);

/* Explicit Chip-Index Operations (use EZP2019_INVALID_CHIP_INDEX for JEDEC auto-detection) */
EZP2019_API int ezp2019_read_chip(ezp2019_handle_t handle, size_t chip_index, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort_flag);
EZP2019_API int ezp2019_write_chip(ezp2019_handle_t handle, size_t chip_index, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort_flag);
EZP2019_API int ezp2019_verify_chip(ezp2019_handle_t handle, size_t chip_index, int fd, ezp2019_callback_t callback, void *context, const volatile bool *abort_flag, bool *is_matched);
EZP2019_API int ezp2019_erase_chip(ezp2019_handle_t handle, size_t chip_index, const volatile bool *abort_flag);

EZP2019_API const char *ezp2019_error_string(int error);
EZP2019_API size_t      ezp2019_get_num_chips(void);
EZP2019_API size_t      ezp2019_find_chip_index(const char *chip_type, const char *manufacturer, const char *chip_name);
EZP2019_API uint32_t    ezp2019_get_ic_id(size_t index);
EZP2019_API const char *ezp2019_get_manufacturer_by_id(uint32_t chip_id);
EZP2019_API const char *ezp2019_get_chip_name_by_id(uint32_t chip_id);
EZP2019_API const char *ezp2019_get_chip_type_by_id(uint32_t chip_id);
EZP2019_API uint32_t    ezp2019_get_chip_size_by_id(uint32_t chip_id);
EZP2019_API uint16_t    ezp2019_get_chip_pagesize_by_id(uint32_t chip_id);
EZP2019_API uint16_t    ezp2019_get_chip_protocol_enum_cfg_by_id(uint32_t chip_id);
EZP2019_API uint16_t    ezp2019_get_chip_timing_delay_by_id(uint32_t chip_id);
EZP2019_API uint16_t    ezp2019_get_chip_timeout_retries_by_id(uint32_t chip_id);
EZP2019_API uint32_t    ezp2019_get_chip_flags_by_id(uint32_t chip_id);
EZP2019_API const char *ezp2019_get_manufacturer_by_index(size_t index);
EZP2019_API const char *ezp2019_get_chip_name_by_index(size_t index);
EZP2019_API const char *ezp2019_get_chip_type_by_index(size_t index);
EZP2019_API uint32_t    ezp2019_get_chip_size_by_index(size_t index);
EZP2019_API uint16_t    ezp2019_get_chip_pagesize_by_index(size_t index);
EZP2019_API uint16_t    ezp2019_get_chip_protocol_enum_cfg_by_index(size_t index);
EZP2019_API uint16_t    ezp2019_get_chip_timing_delay_by_index(size_t index);
EZP2019_API uint32_t    ezp2019_get_chip_flags_by_index(size_t index);

#ifdef __cplusplus
}
#endif
