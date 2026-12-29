# EZP2019 / EZP2019+ / EZP2023+ USB Programmer Utility [![Ask DeepWiki](https://img.shields.io/badge/Ask-DeepWiki-blue)](https://deepwiki.com/bokic/ezp2019) [![Docker Pulls](https://img.shields.io/docker/pulls/bokic78/ezp2019)](https://hub.docker.com/repository/docker/bokic78/ezp2019)

Docker image: `docker pull bokic78/ezp2019`

![EZP2019 USB Programmer](img/ezp2019.jpg)

A Linux-based driver and command-line utility for the **EZP2019 / EZP2019+ / EZP2023+ High-Speed USB Programmer**. This project provides an open-source alternative to the proprietary Windows software, allowing users to interact with various memory chips (EEPROM, SPI Flash) directly from the Linux terminal.


## Features

- **Direct USB Communication**: Interacts with the programmer using `libusb-1.0`.
- **Hardware Detection**: Verify connection to the EZP2019 programmer.
- **IC Identification**: Retrieve information about the connected memory chip.
- **Cross-Platform Potential**: Built using C and standard libraries for portability.

## Supported Hardware

- **Device**: EZP2019 / EZP2019+ / EZP2023+ USB Programmer
- **USB VID**: `0x1fc8`
- **USB PID**: `0x310b`, `0x310c`, `0x310d`

## Installation

### Ubuntu (PPA)

`ezp2019` is available via Launchpad PPA (`ppa:bbarbulovski-gmail/ezp2019`):

```bash
sudo add-apt-repository ppa:bbarbulovski-gmail/ezp2019
sudo apt update
sudo apt install ezp2019
```

### Arch Linux (AUR)

`ezp2019` is available on the Arch User Repository ([ezp2019](https://aur.archlinux.org/packages/ezp2019)).

Using an AUR helper (e.g. `yay` or `paru`):
```bash
yay -S ezp2019
```
or
```bash
paru -S ezp2019
```

Or build and install manually with `makepkg`:
```bash
git clone https://aur.archlinux.org/ezp2019.git
cd ezp2019
makepkg -si
```

## Dependencies

Ensure the following dependencies are installed on your system:

- `libusb-1.0`
- `pkg-config`
- `cmake` (3.10 or higher)
- A C23 compatible compiler (e.g., GCC 14+)

On Ubuntu/Debian:
```bash
sudo apt update
sudo apt install libusb-1.0-0-dev pkg-config cmake gcc
```

## Build Instructions

Use the provided `build.sh` script to configure and build the project:

```bash
./build.sh
```

This will create a `build` directory containing the `ezp2019` executable and a `libezp2019.so` shared library.

## USB Permissions (Linux)

By default, most Linux distributions restrict access to USB devices for non-root users. To allow all users to access the EZP2019 programmer without `sudo`, you can install a udev rule:

1. **Create the rule file (or copy `99-ezp2019.rules`):**
   ```bash
   sudo cp 99-ezp2019.rules /etc/udev/rules.d/99-ezp2019.rules
   ```

2. **Reload and apply the rules:**
   ```bash
   sudo udevadm control --reload-rules && sudo udevadm trigger
   ```

3. **Replug the device:**
   Unplug and replug your EZP2019 programmer for the changes to take effect.

## Usage

Run the utility from the `build` directory:

```bash
./build/ezp2019 [-c <chip>] [-s <speed>] <command> [args]
```

### Available Commands

- `is_connected`: Checks if the EZP2019 programmer is connected.
- `connected_ic`: Retrieves ID/data from the connected IC.
- `list_chips [filter]`: Lists supported chips (optionally filtered by name, vendor, type, or JEDEC ID).
- `read_ic`: Reads the entire contents of the connected IC.
- `write_ic`: Writes data from stdin to the connected IC.
- `verify_ic`: Verifies the contents of the connected IC against stdin.
- `erase_ic`: Erases the connected IC.

Use `-c, --chip <chip>` (by `NAME`, `VENDOR,NAME`, `TYPE,VENDOR,NAME`, or numeric index from `list_chips`) to select EEPROMs without hardware JEDEC IDs or to disambiguate SPI Flash chips that share a JEDEC ID.

Use `-s, --speed <speed>` (`12MHz` default, `6MHz`, `3MHz`, `1.5MHz`, `750kHz`, `375kHz`) to lower the SPI clock for long leads or in-circuit (`ISP`) programming (`1.5MHz`–`375kHz` require `EZP2019+` / `EZP2023+`).

### Example
Checking if the programmer is connected:
```bash
./build/ezp2019 is_connected
```
Checking connected IC info:
```bash
./build/ezp2019 connected_ic
```
Listing supported 24-series EEPROMs:
```bash
./build/ezp2019 list_chips 24_EEPROM
```
Reading contents of an auto-detected SPI Flash to a file:
```bash
./build/ezp2019 read_ic > output.bin
```
Reading an explicitly selected EEPROM:
```bash
./build/ezp2019 -c AT24C256 read_ic > eeprom.bin
```
Reading an SPI Flash at a slower clock (e.g. for ISP):
```bash
./build/ezp2019 -s 750kHz read_ic > output.bin
```
Writing contents of a file to the connected IC:
```bash
./build/ezp2019 write_ic < input.bin
```
Verifying the contents of a file against the connected IC:
```bash
./build/ezp2019 verify_ic < input.bin
```
Erasing the connected IC:
```bash
./build/ezp2019 erase_ic
```
## EZP2019 in Docker

Pre-built Docker images are available on Docker Hub at [bokic78/ezp2019](https://hub.docker.com/repository/docker/bokic78/ezp2019).

### Running from Docker Hub
You can pull the pre-built image and run it directly.

#### 1. Pull the image:
```bash
sudo docker pull bokic78/ezp2019:latest
```

#### 2. Run the interactive shell inside the container:
```bash
# Privileged mode is required to access USB devices
sudo docker run -it --rm --privileged bokic78/ezp2019:latest sh
```

#### 3. Run utility commands directly:
The container's entrypoint automatically forwards subcommand arguments directly to `ezp2019`. For example:

* **Check connection:**
  ```bash
  sudo docker run --rm --privileged bokic78/ezp2019:latest is_connected
  ```

* **Read chip content to a file:**
  ```bash
  sudo docker run --rm --privileged bokic78/ezp2019:latest read_ic > output.bin
  ```

* **Write chip content from a local file:**
  ```bash
  sudo docker run --rm -i --privileged bokic78/ezp2019:latest write_ic < input.bin
  ```

### Building a local image
If you prefer to build the image locally and automatically tag the binary with the current git version, run:

```bash
sudo docker build . -t ezp2019 --build-arg VERSION=$(git describe --tags --abbrev=0)
```
*(If you run without `--build-arg VERSION`, it will default to version `0.0.0-unknown`)*

**Usage (Local Image):**
```bash
sudo docker run -it --privileged ezp2019 sh
```

## Development Tools

### Chip Database Generator

The project includes a Python script to merge `ezp2019.dat`, `ezp2019+.dat`, and `ezp2023+.dat` into a unified C header file (`ezp2019_chips.h`). This is useful for updating the list of supported devices.

**Usage:**
```bash
python3 ezp2019_gen_header.py ezp2019.dat ezp2019+.dat ezp2023+.dat -o ezp2019_chips.h
```

## License


This project is licensed under the **MIT License**. See the [LICENSE](LICENSE) file for details.

---
Copyright (c) 2025 Boris Barbulovski
