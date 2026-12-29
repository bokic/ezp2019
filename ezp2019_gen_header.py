#!/usr/bin/env python3
import argparse
import os
import struct
import sys

RECORD_SIZE = 68
STRUCT_FORMAT = "<48sIIHHH2xI"

# Flags constants for header formatting
FLAG_MASKS = [
    (0x00000002, "EZP_OP_UNKNOWN"),
    (0x00010000, "EZP_OP_SUPPORTS_ERASE"),
    (0x00040000, "EZP_OP_SECTOR_ERASE"),
    (0x01000000, "EZP_OP_UI_SYNC_1V8"),
    (0x02000000, "EZP_OP_VCC_5V"),
]


def parse_dat_file(input_bin):
    """Parses a 68-byte-record .dat database into primary ordered entries and alternate JEDEC IDs."""
    primary = {}
    extra_ids = []

    try:
        with open(input_bin, "rb") as f:
            while True:
                data = f.read(RECORD_SIZE)
                if len(data) < RECORD_SIZE:
                    break

                # binary unpack:
                # 0x00-0x2F: 48s Name string
                # 0x30-0x33: I   JEDEC Chip ID
                # 0x34-0x37: I   Size/Capacity
                # 0x38-0x39: H   Page Size (e.g. 256 = 0x0100)
                # 0x3A-0x3B: H   Protocol Enum & Config Flags (proto_enum_cfg)
                # 0x3C-0x3D: H   Timing Delay (e.g. 1000 = 0x03E8)
                # 0x3E-0x3F: 2x  Unused / vestigial XML association ID (always 0x0000)
                # 0x40-0x43: I   Operation Mask (flags)
                (raw_name, chip_id, size, pagesize, proto_enum_cfg, timing_delay, flags) = struct.unpack(STRUCT_FORMAT, data)

                name_str = raw_name.decode("gb18030").split("\0")[0]
                name_str = name_str.replace("（", "(").replace("）", ")")
                if not name_str:
                    break

                parts = name_str.split(",")
                if len(parts) != 3:
                    continue

                key = (
                    parts[0].replace('"', '\\"'),
                    parts[1].replace('"', '\\"'),
                    parts[2].replace('"', '\\"'),
                )
                fields = (chip_id, size, pagesize, proto_enum_cfg, timing_delay, flags)

                if key not in primary:
                    primary[key] = fields
                elif chip_id > 0xFF and chip_id != primary[key][0]:
                    extra_ids.append((key, chip_id))
    except Exception as e:
        print(f"Error reading {input_bin}: {e}", file=sys.stderr)
        sys.exit(1)

    return primary, extra_ids


def merge_chip_databases(input_paths):
    """Merges one or more .dat chip databases into a single deduplicated superset list."""
    parsed = [parse_dat_file(p) for p in input_paths]
    merged = {}

    if len(parsed) == 1:
        merged = dict(parsed[0][0])
    elif len(parsed) == 2:
        for primary, _ in parsed:
            merged.update(primary)
    else:
        # 3-way superset merge: base (ezp2019.dat), branch A (ezp2019+.dat), branch B (ezp2023+.dat)
        base19, _ = parsed[0]
        plus19, _ = parsed[1]
        plus23, _ = parsed[2]

        plus23_id_counts = {}
        for f in plus23.values():
            if f[0] != 0:
                plus23_id_counts[f[0]] = plus23_id_counts.get(f[0], 0) + 1

        for key, f19p in plus19.items():
            if key in plus23:
                f23p = plus23[key]
                f19 = base19.get(key)
                if f23p == f19p or (f19 is not None and f23p == f19):
                    merged[key] = f19p
                else:
                    # Prefer 2023+ updates, but keep unique 2019+ JEDEC IDs if 2023+ collapsed them onto a shared ID
                    if (
                        f19p[0] > 0xFF
                        and f23p[0] != f19p[0]
                        and f19p[0] not in plus23_id_counts
                        and plus23_id_counts.get(f23p[0], 0) > 1
                    ):
                        merged[key] = (f19p[0],) + f23p[1:]
                    else:
                        merged[key] = f23p
            else:
                merged[key] = f19p

        existing_ids = {f[0] for f in merged.values() if f[0] != 0}

        for key, f23p in plus23.items():
            if key not in merged:
                f19 = base19.get(key)
                if f19 is not None and f23p == f19:
                    if f23p[0] == 0 or f23p[0] not in existing_ids:
                        merged[key] = f23p
                        if f23p[0] != 0:
                            existing_ids.add(f23p[0])
                else:
                    merged[key] = f23p
                    if f23p[0] != 0:
                        existing_ids.add(f23p[0])

        for key, f19 in base19.items():
            if key not in merged and (f19[0] == 0 or f19[0] not in existing_ids):
                merged[key] = f19
                if f19[0] != 0:
                    existing_ids.add(f19[0])

    chips_data = []
    existing_ids = {f[0] for f in merged.values() if f[0] != 0}

    for key, (chip_id, size, pagesize, proto_enum_cfg, timing_delay, flags) in merged.items():
        chips_data.append({
            "type": key[0],
            "manuf": key[1],
            "name": key[2],
            "id": chip_id,
            "size": size,
            "pagesize": pagesize,
            "proto_enum_cfg": proto_enum_cfg,
            "timing_delay": timing_delay,
            "flags": flags,
        })

    # Preserve any secondary valid JEDEC IDs (e.g. SANYO LE25FW406M 0x00621A)
    for _, extra_ids in parsed:
        for key, alt_id in extra_ids:
            if alt_id not in existing_ids and key in merged:
                _, size, pagesize, proto_enum_cfg, timing_delay, flags = merged[key]
                chips_data.append({
                    "type": key[0],
                    "manuf": key[1],
                    "name": key[2],
                    "id": alt_id,
                    "size": size,
                    "pagesize": pagesize,
                    "proto_enum_cfg": proto_enum_cfg,
                    "timing_delay": timing_delay,
                    "flags": flags,
                })
                existing_ids.add(alt_id)

    return chips_data


def generate_header(input_bins, output_header):
    """Merges .dat databases and generates a C header file with aligned columns."""
    chips_data = merge_chip_databases(input_bins)

    known_mask = 0
    for bit, _ in FLAG_MASKS:
        known_mask |= bit

    rows = []
    for c in chips_data:
        op_flags = [name for bit, name in FLAG_MASKS if c["flags"] & bit]
        if op_flags:
            remaining = c["flags"] & ~known_mask
            if remaining:
                op_flags.append(f"0x{remaining:08X}")
            op_mask_str = " | ".join(op_flags)
        else:
            op_mask_str = f"0x{c['flags']:08X}"

        rows.append([
            f'"{c["type"]}",',
            f'"{c["manuf"]}",',
            f'"{c["name"]}",',
            f'0x{c["id"]:08X},',
            f'0x{c["size"]:08X},',
            f'0x{c["pagesize"]:04X},',
            f'0x{c["proto_enum_cfg"]:04X},',
            f'0x{c["timing_delay"]:04X},',
            f'{op_mask_str}',
        ])

    col_widths = []
    if rows:
        for i in range(len(rows[0])):
            col_widths.append(max(len(row[i]) for row in rows))

    with open(output_header, "w") as f:
        f.write("#pragma once\n\n")
        f.write("#include <stdint.h>\n")
        f.write("#include <stddef.h>\n\n")

        f.write("#define EZP_PROTO_SPI_FLASH      0x00\n")
        f.write("#define EZP_PROTO_24_EEPROM      0x01\n")
        f.write("#define EZP_PROTO_93_EEPROM      0x02\n")
        f.write("#define EZP_PROTO_25_EEPROM      0x03\n")
        f.write("#define EZP_PROTO_95_EEPROM      0x04\n\n")

        f.write("#define EZP_CFG_NONE             0x00\n")
        f.write("#define EZP_CFG_QUAD_SPI         0x01\n")
        f.write("#define EZP_CFG_MW_8BIT_46       0x07\n")
        f.write("#define EZP_CFG_MW_8BIT_56       0x09\n")
        f.write("#define EZP_CFG_1V8_MODE         0x10\n")
        f.write("#define EZP_CFG_MW_16BIT_46      0x57\n")
        f.write("#define EZP_CFG_MW_16BIT_57      0x58\n")
        f.write("#define EZP_CFG_MW_16BIT_56      0x59\n")
        f.write("#define EZP_CFG_MW_16BIT_76      0x5A\n")
        f.write("#define EZP_CFG_MW_16BIT_86      0x5B\n")
        f.write("#define EZP_CFG_WP_DISABLE       0x80\n\n")

        f.write("#define EZP_OPFLAG_NONE          0x00\n")
        f.write("#define EZP_OPFLAG_LOW_VOLT      0x01\n\n")

        f.write("#define EZP_OP_UNKNOWN           0x00000002\n")
        f.write("#define EZP_OP_SUPPORTS_ERASE    0x00010000 /* Chip supports Erase functionality. Enables 'ToolErase' button in the UI. */\n")
        f.write("#define EZP_OP_SECTOR_ERASE      0x00040000 /* Chip supports 4KB Sector Erase. Enables the Sector Erase mode. */\n")
        f.write("#define EZP_OP_UI_SYNC_1V8       0x01000000 /* Syncs UI when 1.8V low-voltage chips are selected. Sets bit 0 at packet offset 0x1c. */\n")
        f.write("#define EZP_OP_VCC_5V            0x02000000 /* Selects 5.0V VCC on EZP2019+ / EZP2023+ hardware. */\n\n")

        f.write("#define EZP_CMD_ERASE            0x04\n")
        f.write("#define EZP_CMD_READ_EE          0x05\n")
        f.write("#define EZP_CMD_READ_SPI         0x07\n")
        f.write("#define EZP_CMD_RESET            0x08\n")
        f.write("#define EZP_CMD_CONNECT          0x09\n")
        f.write("#define EZP_CMD_STATUS           0x0A\n")
        f.write("#define EZP_CMD_WRITE            0x0B\n")
        f.write("#define EZP_CMD_VERIFY           0x0C\n\n")

        f.write("#define EZP_ERASE_CHIP           0x00\n")
        f.write("#define EZP_ERASE_SECTOR         0x01\n\n")

        f.write("#define EZP_SPEED_12MHZ          0x00\n")
        f.write("#define EZP_SPEED_6MHZ           0x01\n")
        f.write("#define EZP_SPEED_3MHZ           0x02\n")
        f.write("#define EZP_SPEED_1_5MHZ         0x03\n")
        f.write("#define EZP_SPEED_750KHZ         0x04\n")
        f.write("#define EZP_SPEED_375KHZ         0x05\n\n")

        f.write("typedef enum {\n")
        f.write("    CHIP_ID_UNKNOWN = 0,\n")
        seen_enums = set()
        for c in chips_data:
            safe_name = c["name"].replace("-", "_").replace("(", "_").replace(")", "_").replace("@", "_").replace(".", "_").replace(" ", "_")
            enum_name = f"CHIP_ID_{c['manuf']}_{safe_name}"
            if enum_name not in seen_enums:
                f.write(f"    {enum_name},\n")
                seen_enums.add(enum_name)
        f.write("    CHIP_ID_COUNT\n")
        f.write("} ChipID;\n\n")

        f.write("typedef struct {\n")
        f.write("    const char *chip_type;\n")
        f.write("    const char *manufacturer;\n")
        f.write("    const char *chip_name;\n")
        f.write("    uint32_t chip_id;\n")
        f.write("    uint32_t size;\n")
        f.write("    uint16_t pagesize;\n")
        f.write("    uint16_t proto_enum_cfg;\n")
        f.write("    uint16_t timing_delay;\n")
        f.write("    uint32_t flags;\n")
        f.write("} Chip;\n\n")
        f.write("_Static_assert(sizeof(Chip) == 48, \"Chip struct must be exactly 48 bytes\");\n\n")

        f.write("static const Chip ezp2019_chips[] = {\n")
        for row in rows:
            f.write("    { ")
            for i, val in enumerate(row):
                padding = " " * (col_widths[i] - len(val))
                f.write(f"{val}{padding} ")
            f.write("},\n")

        f.write("};\n\n")
        f.write("static const size_t ezp2019_num_chips = sizeof(ezp2019_chips) / sizeof(ezp2019_chips[0]);\n")


if __name__ == "__main__":
    script_dir = os.path.dirname(os.path.abspath(__file__))
    default_inputs = [
        os.path.join(script_dir, "ezp2019.dat"),
        os.path.join(script_dir, "ezp2019+.dat"),
        os.path.join(script_dir, "ezp2023+.dat"),
    ]

    parser = argparse.ArgumentParser(description="EZP2019 Code Generator: merges .dat databases and generates a C header.")
    parser.add_argument("inputs", nargs="*", help="Input binary databases (default: ezp2019.dat ezp2019+.dat ezp2023+.dat)")
    parser.add_argument("-o", "--output", help="Output C header file", default="ezp2019_chips.h")
    args = parser.parse_args()

    input_bins = args.inputs if args.inputs else default_inputs
    generate_header(input_bins, args.output)
    print(f"Header generated: {args.output}")
