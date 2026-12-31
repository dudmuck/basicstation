[![regr-tests](https://github.com/lorabasics/basicstation/actions/workflows/regr-tests.yml/badge.svg?branch=master)](https://github.com/lorabasics/basicstation/actions/workflows/regr-tests.yml?query=branch%3Amaster)

# LoRa Basics™ Station

> **This is the branch `sdr-radio` of a fork.** It makes a LoRaWAN gateway out of a software defined radio (SDR) and [gr-lora_sdr](https://github.com/dudmuck/gr-lora_sdr/tree/multi-sf-better-sync), without a LoRa concentrator. The branch stays separate: it isn't merged into `master` or into the original [Basic Station](https://github.com/lorabasics/basicstation). The next section shows how to use it. The sections after it are those of Basic Station 2.0.6.

## Gateway with an SDR

```
LoRaWAN devices  <- radio ->  SDR  <- USB ->  station_bridge  <- socket ->  Station          <- internet ->  network server
                                              of gr-lora_sdr                variant `sdr`
```

Station usually has a driver for a concentrator such as the SX1301. In the variant `sdr`, [lgwsdr.c](src/lgwsdr.c) takes its place and connects to `station_bridge`, a program of gr-lora_sdr that receives and sends with the SDR. Both programs run on the same computer. Station passes on the channels that the network server wants, and `station_bridge` receives all of them at the same time.

So far, it has only been tested with a LimeSDR Mini 2, by cable and in the US915 band. See [Tests and limits](#tests-and-limits).

#### Step 1: Installing gr-lora_sdr

`station_bridge` is in the branch `multi-sf-better-sync` of a fork, not in the original gr-lora_sdr. It needs GNU Radio 3.10 and [SoapySDR](https://github.com/pothosware/SoapySDR) with its Python module and the driver for the radio. These are the packages for a LimeSDR in Ubuntu 26.04:

``` sourceCode
sudo apt install git make cmake g++ gnuradio-dev python3-soapysdr soapysdr-module-lms7
git clone -b multi-sf-better-sync https://github.com/dudmuck/gr-lora_sdr.git
cd gr-lora_sdr
mkdir build
cd build
cmake ..
make -j4
sudo make install
sudo ldconfig
```

If a conda environment is active, the build takes the GNU Radio of that environment. It then needs SoapySDR and the driver as well.

#### Step 2: Compiling Station

``` sourceCode
git clone -b sdr-radio https://github.com/dudmuck/basicstation.git
cd basicstation
make platform=linux variant=sdr
```

The result is `build-linux-sdr/bin/station`. The variant is only for the platform `linux`.

#### Step 3: Making a folder for the gateway

Register the gateway at the network server first. It needs an EUI, a frequency plan and a key for the connection of Basic Station (LNS). At The Things Stack, this is an API key with the right to link as a gateway.

Then make a folder with four files, for example `~/sdr-gateway`. The first one is `station.conf`:

``` json
{
    "SX1301_conf": {
        "lorawan_public": true,
        "clksrc": 1,
        "device": "/run/user/1000/lora_radio",
        "radio_0": { "type": "SX1257", "rssi_offset": 0, "tx_enable": true },
        "radio_1": { "type": "SX1257", "rssi_offset": 0, "tx_enable": false }
    },
    "station_conf": {
        "routerid": "AA-BB-CC-DD-EE-FF-00-11",
        "log_file": "stderr",
        "log_level": "VERBOSE"
    }
}
```

*  `device` is the path of the socket between both programs, with 63 characters at most. `1000` is the number of the user (`id -u`).
*  `routerid` is the EUI of the gateway.
*  Leave the entries for the SX1301 and the SX1257 as they are. Station needs them, but the radio is set with the options of `station_bridge`.

The other files are the address of the server, the certificate that it is checked with, and the key. For The Things Stack:

``` sourceCode
cd ~/sdr-gateway
echo 'wss://<address of the server>:8887' > tc.uri
curl -o tc.trust https://letsencrypt.org/certs/isrgrootx1.pem
(umask 077; read -rsp 'Key: ' KEY; printf 'Authorization: Bearer %s\r\n' "$KEY" > tc.key)
```

#### Step 4: Starting both programs

Start `station_bridge` first. If it isn't running, Station tries again after 10 s. These are the settings of the tests, for a LimeSDR Mini 2 and US915:

``` sourceCode
python3 -m gnuradio.lora_sdr.station_bridge /run/user/1000/lora_radio \
    --rx-gain 30 --rx-antenna LNAW --rx-bandwidth 2.5e6 \
    --tx-gain 35 --tx-antenna BAND2 --tx-freq 925.4e6
```

**Without `--tx-gain`, nothing is sent**, so devices can't join. Only transmit into a cable or where it is allowed: the power that the server wants is ignored, and only `--tx-gain` decides about it. `--tx-freq` is the middle of all frequencies for sending, here 923.3 to 927.5 MHz. Another SDR needs `--device` with the arguments for SoapySDR, and its own antennas and gains.

Then start Station in a second terminal, in the folder `basicstation`:

``` sourceCode
build-linux-sdr/bin/station --home ~/sdr-gateway
```

Once Station has the channels from the server, `station_bridge` prints `radio started`, and Station prints `Concentrator started`. After that, Station prints a line with `RX` for each frame, because of the `log_level` in `station.conf`.

*  With the option `-d`, Station starts itself again when it ends, for example because the radio has stopped. `station_bridge` needs a service manager such as systemd for that.
*  `station_bridge` takes much less processor time if it may only use one or two cores, for example with `taskset -c 0 python3 -m ...`. With eight channels, a wide one and a Core i7-12700, it was 0.5 cores on one core and 2.0 without a limit.

The [description of `station_bridge`](https://github.com/dudmuck/gr-lora_sdr/tree/multi-sf-better-sync#gateway-with-basic-station) has more about its options, the level of the signals (RSSI) and the measurements.

#### Tests and limits

*  **LoRaWAN device and The Things Stack:** in four runs of 7 to 20 minutes on the channels of US915 sub-band 2, the device joined, all 70 frames on these channels arrived at the server, and the device received all 26 answers that Station sent, two of them in the second receive window.
*  **Ten hours** with an LR1110 and a small network server, on nine channels: all 7044 frames arrived at the server, and the LR1110 received 7043 of the 7044 answers.
*  **Not tested:** antennas, weak signals, other bands and other SDRs.
*  **Not possible:** FSK, listen before talk (LBT) and beacons of class B.
*  **Late answers:** Station passes a frame to the radio 60 ms before its start, instead of the usual 20 ms, and drops one that comes later. The Things Stack usually sends an answer for the first receive window 3 to 4.4 s ahead. In the tests, only one message was dropped, which was queued at the last moment on purpose.

The counter for the time of frames is the sample clock of the SDR.

## About Basic Station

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

#### SDR (Linux OS as HOST + LimeSDR or another SDR + gr-lora_sdr)

See [Gateway with an SDR](#gateway-with-an-sdr).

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
