[![regr-tests](https://github.com/lorabasics/basicstation/actions/workflows/regr-tests.yml/badge.svg?branch=master)](https://github.com/lorabasics/basicstation/actions/workflows/regr-tests.yml?query=branch%3Amaster)

# LoRa Basics™ Station

[Basic Station](https://doc.sm.tc/station) is a LoRaWAN Gateway implementation, including features like

*  **Ready for LoRaWAN Classes A, B, and C**
*  **Unified Radio Abstraction Layer supporting Concentrator Reference Designs [v1.5](https://doc.sm.tc/station/gw_v1.5.html), [v2](https://doc.sm.tc/station/gw_v2.html) and [Corecell](https://doc.sm.tc/station/gw_corecell.html)**

*  **Powerful Backend Protocols** (read [here](https://doc.sm.tc/station/tcproto.html) and [here](https://doc.sm.tc/station/cupsproto.html))
    -  Centralized update and configuration management
    -  Centralized channel-plan management
    -  Centralized time synchronization and transfer
    -  Various authentication schemes (client certificate, auth tokens)
    -  Remote interactive shell

*  **Lean Design**
    -  No external software dependencies (except mbedTLS and libloragw/-v2)
    -  Portable C code, no C++, dependent only on GNU libc
    -  Easily portable to Linux-based gateways and embedded systems
    -  No dependency on local time keeping
    -  No need for incoming connections

## Documentation

The full documentation is available at [https://doc.sm.tc/station](https://doc.sm.tc/station).

### High Level Architecture

![High Level Station Architecture](https://doc.sm.tc/station/_images/architecture.png)

## Prerequisites

Building the Station binary from source, requires

* gcc (C11 with GNU extensions)
* GNU make
* git
* bash

## First Steps

The following is a three-step quick start guide on how to build and run Station. It uses a Raspberry Pi as host platform and assumes a Concentrator Reference Design 1.5 compatible radio board connected via SPI, and assumes that SPI port is enabled using the [raspi-config](https://www.raspberrypi.org/documentation/configuration/raspi-config.md) tool. In this example the build process is done on the target platform itself (the make environment also supports cross compilation in which case the toolchain is expected in `~/toolchain-$platform` - see [setup.gmk](setup.gmk)).

#### Step 1: Cloning the Station Repository

``` sourceCode
git clone https://github.com/lorabasics/basicstation.git
```

#### Step 2: Compiling the Station Binary

``` sourceCode
cd basicstation
make platform=rpi variant=std
```

The build process consists of the following steps:

*  Fetch and build dependencies, namely [mbedTLS](https://github.com/ARMmbed/mbedtls) and [libloragw](https://github.com/Lora-net/lora_gateway)
*  Setup build environment within subdirectory `build-$platform-$variant/`
*  Compile station source files into executable `build-$platform-$variant/bin/station`

#### Step 3: Running the Example Configuration on a Raspberry Pi

``` sourceCode
cd examples/live-s2.sm.tc
RADIODEV=/dev/spidev0.0 ../../build-rpi-std/bin/station
```

**Note:** The SPI device for the radio MAY be passed as an environment variable using `RADIODEV`.

The example configuration connects to a public test server [s2.sm.tc](wss://s2.sm.tc) through which Station fetches all required credentials and a channel plan matching the region as determined from the IP address of the gateway. Provided there are active LoRa devices in proximity, received LoRa frames are printed in the log output on `stderr`.

## Instruction for Supported Platfroms

#### Corecell Platform (Raspberry Pi as HOST + [SX1302CxxxxGW Concentrator](https://www.semtech.com/products/wireless-rf/lora-gateways/sx1302cxxxgw1))

##### Compile and Running the Example

``` sourceCode
cd basicstation
make platform=corecell variant=std
cd examples/corecell
./start-station.sh -l ./lns-ttn
```

This example configuration for Corecell connects to [The Things Network](https://www.thethingsnetwork.org/) public LNS. The example [station.conf](station.conf) file holds the required radio configurations and station fetches the channel plan from the configured LNS url ([tc.uri](tc.uri)).

Note: SPI port requires to be activated on Raspberry Pi thanks to [raspi-config](https://www.raspberrypi.org/documentation/configuration/raspi-config.md) tool.

#### PicoCell Gateway (Linux OS as HOST + [SX1308 USB Reference design](https://www.semtech.com/products/wireless-rf/lora-gateways/sx1308p868gw))


##### Compile and Running the Example

``` sourceCode
cd basicstation
make platform=linuxpico variant=std
cd examples/live-s2.sm.tc
RADIODEV=/dev/ttyACM0 ../../build-linuxpico-std/bin/station
```

**Note:** The serial device for the PicoCell MAY be passed as an environment variable using `RADIODEV`.

#### SDR (Linux OS as HOST + LimeSDR or another SDR + [gr-lora_sdr](https://github.com/tapparelj/gr-lora_sdr))

With the variant `sdr`, Station has no driver for a concentrator. Instead, it connects to a program that receives and sends with an SDR: `station_bridge` of gr-lora_sdr. It is in the branch [multi-sf-better-sync](https://github.com/dudmuck/gr-lora_sdr/tree/multi-sf-better-sync#gateway-with-basic-station) of a fork, not in the original gr-lora_sdr. Its options and limits are described there. FSK, LBT and beacons are not possible.

Tested with a LimeSDR Mini 2, connected to an LR1110 by cable, and a small network server, with nine channels: in ten hours, all 7044 frames arrived at the server, and the LR1110 received 7043 of the 7044 answers.

Tested with a real LoRaWAN device and The Things Stack as well, by cable, on the channels of US915 sub-band 2: the device joined, all 38 frames on these channels arrived at the server, and the device received all 12 answers that Station sent, two of them in the second receive window. The server sends an answer right away, and Station keeps it until shortly before its start: the ones for the first window came 3 to 4.4 s ahead. With this variant, Station passes a frame to the radio 60 ms before its start, instead of the usual 20 ms, and drops one that comes later. This happened to one more message, which was queued at the last moment on purpose, for the test of the second window. It came 45 ms before its start.

``` sourceCode
cd basicstation
make platform=linux variant=sdr
```

In `station.conf`, the parameter `device` is the path of the program's socket, with 63 characters at most. Start the program first:

``` sourceCode
python3 -m gnuradio.lora_sdr.station_bridge /run/user/1000/lora_radio
build-linux-sdr/bin/station --home <folder with station.conf> -d
```

The program takes much less processor time if it may only use one or two cores, for example with `taskset -c 0`. Its description has the measurements.

The counter for the time of frames is the sample clock of the SDR (see [lgwsdr.c](src/lgwsdr.c)).

## Next Steps

Next,

*  consult the help menu of Station via `station --help`,
*  inspect the `station.conf` and `cups-boot.*` [example configuration files](/examples/live-s2.sm.tc),
*  tune your local [configuration](https://doc.sm.tc/station/conf.html),
*  learn how to [compile Station](https://doc.sm.tc/station/compile.html) for your target platform.

Check out the other examples:

*  [Simulation Example](/examples/simulation) - An introduction to the simulation environment.
*  [CUPS Example](/examples/cups) - Demonstration of the CUPS protocol within the simulation environment.
*  [Station to Pkfwd Protocol Bridge Example](/examples/station2pkfwd) - Connect Basic Station to LNS supporting the legacy protocol.

## Usage

The Station binary accepts the following command-line options:

```
Usage: station [OPTION...]

  -d, --daemon               First check if another process is still alive. If
                             so do nothing and exit. Otherwise fork a worker
                             process to operate the radios and network
                             protocols. If the subprocess died respawn it with
                             an appropriate back off.
  -f, --force                If a station process is already running, kill it
                             before continuing with requested operation mode.
  -h, --home=DIR             Home directory for configuration files. Default is
                             the current working directory. Overrides
                             environment STATION_DIR.
  -i, --radio-init=cmd       Program/script to run before reinitializing radio
                             hardware. By default nothing is being executed.
                             Overrides environment STATION_RADIOINIT.
  -k, --kill                 Kill a currently running station process.
  -l, --log-level=LVL|0..7   Set a log level LVL=#loglvls# or use a numeric
                             value. Overrides environment STATION_LOGLEVEL.
  -L, --log-file=FILE[,SIZE[,ROT]]
                             Write log entries to FILE. If FILE is '-' then
                             write to stderr. Optionally followed by a max file
                             SIZE and a number of rotation files. If ROT is 0
                             then keep only FILE. If ROT is 1 then keep one
                             more old log file around. Overrides environment
                             STATION_LOGFILE.
  -N, --no-tc                Do not connect to a LNS. Only run CUPS
                             functionality.
  -p, --params               Print current parameter settings.
  -t, --temp=DIR             Temp directory for frequently written files.
                             Default is /tmp. Overrides environment
                             STATION_TEMPDIR.
  -x, --eui-prefix=id6       Turn MAC address into EUI by adding this prefix.
                             If the argument has value ff:fe00:0 then the EUI
                             is formed by inserting FFFE in the middle. If
                             absent use MAC or routerid as is. Overrides
                             environment STATION_EUIPREFIX.
  -?, --help                 Give this help list
      --usage                Give a short usage message
  -v, --version              Print station version.

Mandatory or optional arguments to long options are also mandatory or optional
for any corresponding short options.
```
