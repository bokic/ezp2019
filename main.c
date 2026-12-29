#include "ezp2019.h"

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>


static volatile bool abort_flag = false;

static void ctrl_c_handler(int signum)
{
    if (signum == SIGINT)
    {
        abort_flag = true;
    }
}

static void progress_callback(size_t processed, size_t total, void *context)
{
    (void)context;

    size_t percentage = (processed * 100) / total;

    fprintf(stderr, "\rProgress: %zu / %zu (%zu%%)", processed, total, percentage);
    fflush(stderr);
}

static int ascii_casecmp(const char *a, const char *b)
{
    while (*a && *b)
    {
        unsigned char ca = (unsigned char)tolower((unsigned char)*a++);
        unsigned char cb = (unsigned char)tolower((unsigned char)*b++);
        if (ca != cb) return (int)ca - (int)cb;
    }
    return (int)(unsigned char)tolower((unsigned char)*a) -
           (int)(unsigned char)tolower((unsigned char)*b);
}

static bool ascii_strcasestr(const char *haystack, const char *needle)
{
    if (!needle || !needle[0]) return true;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++)
    {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
        {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static void print_usage(const char *prog)
{
    fprintf(stderr, "Usage: %s [-c <chip>] [-s <speed>] <command> [args]\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -c, --chip <chip>    Select IC by NAME, VENDOR,NAME, TYPE,VENDOR,NAME, or index\n");
    fprintf(stderr, "  -s, --speed <speed>  Set SPI clock: 12MHz (default), 6MHz, 3MHz, 1.5MHz, 750kHz, 375kHz\n");
    fprintf(stderr, "  -h, --help           Show this help message\n");
    fprintf(stderr, "Commands:\n");
    fprintf(stderr, "  is_connected         Check if the programmer is connected\n");
    fprintf(stderr, "  connected_ic         Get information about the connected IC\n");
    fprintf(stderr, "  list_chips [flt]     List supported chips (optional substring/ID filter)\n");
    fprintf(stderr, "  read_ic              Read data from the IC to stdout\n");
    fprintf(stderr, "  write_ic             Write data from stdin to the IC\n");
    fprintf(stderr, "  verify_ic            Verify IC data against stdin\n");
    fprintf(stderr, "  erase_ic             Erase the IC\n");
}

static bool parse_speed_spec(const char *spec, ezp2019_speed_t *out_speed)
{
    if (!spec || !spec[0] || !out_speed) return false;

    static const struct {
        const char *name;
        ezp2019_speed_t speed;
    } map[] = {
        { "12m",      EZP2019_SPEED_12MHZ  },
        { "12mhz",    EZP2019_SPEED_12MHZ  },
        { "0",        EZP2019_SPEED_12MHZ  },
        { "6m",       EZP2019_SPEED_6MHZ   },
        { "6mhz",     EZP2019_SPEED_6MHZ   },
        { "1",        EZP2019_SPEED_6MHZ   },
        { "3m",       EZP2019_SPEED_3MHZ   },
        { "3mhz",     EZP2019_SPEED_3MHZ   },
        { "2",        EZP2019_SPEED_3MHZ   },
        { "1.5m",     EZP2019_SPEED_1_5MHZ },
        { "1.5mhz",   EZP2019_SPEED_1_5MHZ },
        { "1500k",    EZP2019_SPEED_1_5MHZ },
        { "1500khz",  EZP2019_SPEED_1_5MHZ },
        { "3",        EZP2019_SPEED_1_5MHZ },
        { "750k",     EZP2019_SPEED_750KHZ },
        { "750khz",   EZP2019_SPEED_750KHZ },
        { "0.75m",    EZP2019_SPEED_750KHZ },
        { "0.75mhz",  EZP2019_SPEED_750KHZ },
        { "4",        EZP2019_SPEED_750KHZ },
        { "375k",     EZP2019_SPEED_375KHZ },
        { "375khz",   EZP2019_SPEED_375KHZ },
        { "0.375m",   EZP2019_SPEED_375KHZ },
        { "0.375mhz", EZP2019_SPEED_375KHZ },
        { "5",        EZP2019_SPEED_375KHZ },
    };

    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
    {
        if (ascii_casecmp(spec, map[i].name) == 0)
        {
            *out_speed = map[i].speed;
            return true;
        }
    }
    return false;
}

static int cmd_list_chips(const char *filter)
{
    size_t count = ezp2019_get_num_chips();
    for (size_t i = 0; i < count; i++)
    {
        const char *type = ezp2019_get_chip_type_by_index(i);
        const char *manuf = ezp2019_get_manufacturer_by_index(i);
        const char *name = ezp2019_get_chip_name_by_index(i);
        uint32_t size = ezp2019_get_chip_size_by_index(i);
        uint16_t pagesize = ezp2019_get_chip_pagesize_by_index(i);
        uint32_t chip_id = ezp2019_get_ic_id(i);

        char full[256];
        snprintf(full, sizeof(full), "%s,%s,%s 0x%06X", type, manuf, name, chip_id);
        if (filter && !ascii_strcasestr(full, filter))
        {
            continue;
        }

        printf("[%zu] %s,%s,%s (size: %u B, page: %u B, id: 0x%06X)\n",
               i, type, manuf, name, size, pagesize, chip_id);
    }
    return EXIT_SUCCESS;
}

static size_t resolve_chip_spec(const char *spec)
{
    if (!spec || !spec[0])
    {
        fprintf(stderr, "Empty chip specification.\n");
        return EZP2019_INVALID_CHIP_INDEX;
    }

    const char *c1 = strchr(spec, ',');
    if (c1)
    {
        char buf[256];
        if (strlen(spec) >= sizeof(buf))
        {
            fprintf(stderr, "Chip specification too long.\n");
            return EZP2019_INVALID_CHIP_INDEX;
        }
        strcpy(buf, spec);

        char *p1 = strchr(buf, ',');
        *p1++ = '\0';
        char *p2 = strchr(p1, ',');
        size_t idx = EZP2019_INVALID_CHIP_INDEX;
        if (p2)
        {
            *p2++ = '\0';
            idx = ezp2019_find_chip_index(buf, p1, p2);
        }
        else
        {
            idx = ezp2019_find_chip_index(NULL, buf, p1);
        }

        if (idx == EZP2019_INVALID_CHIP_INDEX)
        {
            fprintf(stderr, "Unknown chip '%s'. Run 'list_chips' to see supported chips.\n", spec);
        }
        return idx;
    }

    size_t count = ezp2019_get_num_chips();
    size_t first_idx = EZP2019_INVALID_CHIP_INDEX;
    size_t matches = 0;

    for (size_t i = 0; i < count; i++)
    {
        if (ascii_casecmp(ezp2019_get_chip_name_by_index(i), spec) == 0)
        {
            if (matches == 0) first_idx = i;
            matches++;
        }
    }

    if (matches == 1)
    {
        return first_idx;
    }
    if (matches > 1)
    {
        fprintf(stderr, "Ambiguous chip name '%s' (%zu matches). Specify VENDOR,NAME or TYPE,VENDOR,NAME:\n",
                spec, matches);
        for (size_t i = 0; i < count; i++)
        {
            if (ascii_casecmp(ezp2019_get_chip_name_by_index(i), spec) == 0)
            {
                fprintf(stderr, "  [%zu] %s,%s,%s\n",
                        i,
                        ezp2019_get_chip_type_by_index(i),
                        ezp2019_get_manufacturer_by_index(i),
                        ezp2019_get_chip_name_by_index(i));
            }
        }
        return EZP2019_INVALID_CHIP_INDEX;
    }

    char *endptr = NULL;
    errno = 0;
    unsigned long num = strtoul(spec, &endptr, 10);
    if (errno == 0 && endptr != spec && *endptr == '\0' && num < count)
    {
        return (size_t)num;
    }

    fprintf(stderr, "Unknown chip '%s'. Run 'list_chips' to see supported chips.\n", spec);
    return EZP2019_INVALID_CHIP_INDEX;
}

int main(int argc, char *argv[])
{
    int ret = EXIT_SUCCESS;
    const char *chip_spec = NULL;
    const char *speed_spec = NULL;
    const char *cmd = NULL;
    const char *cmd_arg = NULL;

    signal(SIGINT, ctrl_c_handler);

    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0)
        {
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        }
        else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--chip") == 0)
        {
            if (i + 1 >= argc)
            {
                fprintf(stderr, "Option %s requires an argument.\n", argv[i]);
                return EXIT_FAILURE;
            }
            chip_spec = argv[++i];
        }
        else if (strncmp(argv[i], "--chip=", 7) == 0)
        {
            chip_spec = argv[i] + 7;
        }
        else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--speed") == 0)
        {
            if (i + 1 >= argc)
            {
                fprintf(stderr, "Option %s requires an argument.\n", argv[i]);
                return EXIT_FAILURE;
            }
            speed_spec = argv[++i];
        }
        else if (strncmp(argv[i], "--speed=", 8) == 0)
        {
            speed_spec = argv[i] + 8;
        }
        else if (argv[i][0] == '-')
        {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
        else if (!cmd)
        {
            cmd = argv[i];
        }
        else if (!cmd_arg)
        {
            cmd_arg = argv[i];
        }
        else
        {
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (!cmd)
    {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    if (strcmp(cmd, "list_chips") == 0)
    {
        return cmd_list_chips(cmd_arg);
    }

    if (cmd_arg != NULL)
    {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    size_t selected_chip = EZP2019_INVALID_CHIP_INDEX;
    if (chip_spec != NULL)
    {
        selected_chip = resolve_chip_spec(chip_spec);
        if (selected_chip == EZP2019_INVALID_CHIP_INDEX)
        {
            return EXIT_FAILURE;
        }
        fprintf(stderr, "Selected IC: %s %s (%s, %u bytes)\n",
                ezp2019_get_manufacturer_by_index(selected_chip),
                ezp2019_get_chip_name_by_index(selected_chip),
                ezp2019_get_chip_type_by_index(selected_chip),
                ezp2019_get_chip_size_by_index(selected_chip));
    }

    ezp2019_speed_t selected_speed = EZP2019_SPEED_12MHZ;
    if (speed_spec != NULL && !parse_speed_spec(speed_spec, &selected_speed))
    {
        fprintf(stderr, "Invalid speed '%s'. Supported: 12MHz, 6MHz, 3MHz, 1.5MHz, 750kHz, 375kHz\n", speed_spec);
        return EXIT_FAILURE;
    }

    ezp2019 handle = NULL;
    int res = ezp2019_init(&handle);
    if (res)
    {
        fprintf(stderr, "Failed to initialize EZP2019\n");
        return EXIT_FAILURE;
    }

    if (speed_spec != NULL)
    {
        res = ezp2019_set_speed(handle, selected_speed);
        if (res)
        {
            fprintf(stderr, "Failed to set SPI speed. Error: %s\n", ezp2019_error_string(res));
            ret = EXIT_FAILURE;
            goto exit;
        }
        fprintf(stderr, "SPI Speed: %s\n", ezp2019_speed_string(selected_speed));
    }

    if (strcmp(cmd, "is_connected") == 0)
    {
        bool connected;
        res = ezp2019_is_connected(handle, &connected);
        if (res)
        {
            fprintf(stderr, "Failed to check if connected. Error: %s\n", ezp2019_error_string(res));
            ret = EXIT_FAILURE;
            goto exit;
        }

        printf("Connected: %s\n", connected ? "true" : "false");
    }
    else if (strcmp(cmd, "connected_ic") == 0)
    {
        uint32_t chip_id = 0;
        res = ezp2019_connected_ic(handle, &chip_id);
        if (res)
        {
            fprintf(stderr, "Failed to get connected IC. Error: %s\n", ezp2019_error_string(res));
            ret = EXIT_FAILURE;
            goto exit;
        }

        const char *manufacturer = ezp2019_get_manufacturer_by_id(chip_id);
        const char *chip_name = ezp2019_get_chip_name_by_id(chip_id);
        const char *chip_type = ezp2019_get_chip_type_by_id(chip_id);

        if (manufacturer && chip_name && chip_type)
        {
            printf("Chip Info: %s %s (%s)\n", manufacturer, chip_name, chip_type);

            size_t total = ezp2019_get_num_chips();
            size_t shared = 0;
            for (size_t i = 0; i < total; i++)
            {
                if (ezp2019_get_ic_id(i) == chip_id) shared++;
            }
            if (shared > 1)
            {
                fprintf(stderr, "Note: JEDEC ID 0x%06X is shared by %zu chips (use -c to select):\n",
                        chip_id, shared);
                for (size_t i = 0; i < total; i++)
                {
                    if (ezp2019_get_ic_id(i) == chip_id)
                    {
                        fprintf(stderr, "  [%zu] %s,%s,%s\n",
                                i,
                                ezp2019_get_chip_type_by_index(i),
                                ezp2019_get_manufacturer_by_index(i),
                                ezp2019_get_chip_name_by_index(i));
                    }
                }
            }
        }
        else
        {
            printf("Chip Info: Unknown SPI Flash (JEDEC ID: 0x%06X)\n", chip_id);
        }
    }
    else if (strcmp(cmd, "read_ic") == 0)
    {
        if (selected_chip == EZP2019_INVALID_CHIP_INDEX)
        {
            uint32_t chip_id;
            res = ezp2019_connected_ic(handle, &chip_id);
            if (res != EZP2019_NO_ERROR)
            {
                fprintf(stderr, "Failed to get connected IC. Error: %s\n", ezp2019_error_string(res));
                ret = EXIT_FAILURE;
                goto exit;
            }
        }

        fprintf(stderr, "Reading:\n");
        ret = ezp2019_read_chip(handle, selected_chip, STDOUT_FILENO, progress_callback, NULL, &abort_flag);
        fprintf(stderr, "\n");
        if (ret != EZP2019_NO_ERROR)
        {
            fprintf(stderr, "Failed to read IC. Error: %s\n", ezp2019_error_string(ret));
            ret = EXIT_FAILURE;
            goto exit;
        }

        fprintf(stderr, "Reading done.\n");
    }
    else if (strcmp(cmd, "write_ic") == 0)
    {
        fprintf(stderr, "Writing:\n");
        ret = ezp2019_write_chip(handle, selected_chip, STDIN_FILENO, progress_callback, NULL, &abort_flag);
        fprintf(stderr, "\n");
        if (ret)
        {
            fprintf(stderr, "Failed to write IC. Error: %s\n", ezp2019_error_string(ret));
            ret = EXIT_FAILURE;
            goto exit;
        }

        fprintf(stderr, "Writing done.\n");
    }
    else if (strcmp(cmd, "verify_ic") == 0)
    {
        if (selected_chip == EZP2019_INVALID_CHIP_INDEX)
        {
            uint32_t chip_id;
            ret = ezp2019_connected_ic(handle, &chip_id);
            if (ret != EZP2019_NO_ERROR)
            {
                fprintf(stderr, "Failed to get connected IC. Error: %s\n", ezp2019_error_string(ret));
                ret = EXIT_FAILURE;
                goto exit;
            }
        }

        bool is_matched = false;

        fprintf(stderr, "Verifying:\n");
        ret = ezp2019_verify_chip(handle, selected_chip, STDIN_FILENO, progress_callback, NULL, &abort_flag, &is_matched);
        fprintf(stderr, "\n");
        if (ret)
        {
            fprintf(stderr, "Failed to verify IC. Error: %s\n", ezp2019_error_string(ret));
            ret = EXIT_FAILURE;
            goto exit;
        }

        if (is_matched)
        {
            printf("Data MATCHED!\n");
        }
        else
        {
            printf("Data DID NOT MATCH!\n");
        }
    }
    else if (strcmp(cmd, "erase_ic") == 0)
    {
        char confirm[10];
        fprintf(stderr, "Erasing will erase the entire IC. Are you sure? [y/N]: ");
        if (fgets(confirm, sizeof(confirm), stdin) == NULL || (tolower(confirm[0]) != 'y' && tolower(confirm[0]) != 'Y'))
        {
            fprintf(stderr, "Aborted.\n");
            goto exit;
        }

        fprintf(stderr, "Erasing:\n");
        ret = ezp2019_erase_chip(handle, selected_chip, &abort_flag);
        fprintf(stderr, "\n");
        if (ret)
        {
            fprintf(stderr, "Failed to erase IC. Error: %s\n", ezp2019_error_string(ret));
            ret = EXIT_FAILURE;
            goto exit;
        }

        fprintf(stderr, "Erasing done.\n");
    }
    else
    {
        fprintf(stderr, "Unknown command: %s\n", cmd);
        fprintf(stderr, "Run %s --help to see the list of commands.\n", argv[0]);
        ret = EXIT_FAILURE;
        goto exit;
    }

exit:
    ezp2019_exit(handle);

    return ret;
}
