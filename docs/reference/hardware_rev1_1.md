# Hardware Rev 1.1: UART and RS485 boards

Two boards share revision 1.1: the **UART** board (successor of Rev 1.0) and the new **RS485** board. Both are **designed, not
built**, and no firmware supports them yet. This page describes what the schematics say. Nothing here was measured.

Read on 2026-12-24 from the KiCad files in the [`openhvac`](https://github.com/LinkerLabs/openhvac/tree/main/hardware) repository:
`hardware/uart/rev1.1` and `hardware/rs485/rev1.1`. The RS485 PDF is still a copy of the Rev 1.0 drawing; use its KiCad files.
Values marked *calculated* follow from the parts, not from a test. The board that exists is described in [hardware](hardware.md).

## 1. Pin map

| ESP32 pin | UART Rev 1.0 (built) | UART Rev 1.1 | RS485 Rev 1.1 |
| :--- | :--- | :--- | :--- |
| `IO16` | bus RX | bus RX, **inverted** | bus RX (`RO`) |
| `IO17` | bus TX | bus TX, **inverted** | bus TX (`DI`) |
| `IO15` | - | - | **direction** (`DE` and `/RE` together): high = send, low = receive |
| `IO2` | status LED | **RX pull-up enable** | - |
| `IO13` | - | **status LED**, active high | **status LED**, active high |
| `IO32` | - | input voltage sense | input voltage sense |
| `IO34` | - | 3.3 V rail sense | 3.3 V rail sense |
| `IO33` | 3.3 V rail sense | **RX line level sense** | - |
| `IO0`, `EN`, `IO1`, `IO3` | boot, reset, console | same | same |

The firmware's present Rev 1.1 profile was written before the boards were designed. The schematic is the reference: `IO36`, which that
profile reads, is not connected on either board. `IO4` has a net name and goes nowhere.
All sense pins are on ADC1, so they work while Wi-Fi is on.

**The dangerous difference is `IO2`.** A Rev 1.0 image blinks its LED there; on UART Rev 1.1 that switches the receive pull-up.

## 2. Common to both Rev 1.1 boards

| Part | Rev 1.1 | Compared with Rev 1.0 |
| :--- | :--- | :--- |
| Input | fuse (F1), 24 V TVS (D1), reverse polarity MOSFET (Q1) | same |
| Regulator | SGM61410, 3.3 V, drawn for 5 V to 36 V input | same |
| Input sense | 100k / 6.8k, 10 nF, on `IO32`, after F1 and Q1 | new |
| Rail sense | 100k / 100k, 10 nF, on `IO34` | was on `IO33` |
| Reset | 10k and **1 uF** on `EN` | was 100 nF: the reset rises about ten times slower (10 ms time constant) |
| LED | 1k in series, `IO13` | was `IO2` |
| Size | 50.0 x 25.5 mm | same |

Sense voltages at the pin (*calculated*). Input sense ratio 15.706, rail sense ratio 2.0:

| Measured | Voltage | At the pin |
| :--- | :--- | :--- |
| Input | 5 V / 12 V / 24 V | 0.32 V / 0.76 V / 1.53 V |
| 3.3 V rail | 3.3 V | 1.65 V |

Rev 1.1 can measure both voltages; the firmware's board profile has room for one.

### Connectors

The unit connector is the same 5-pin JST PA. Only pins 4 and 5 depend on the board:

| Pin | UART Rev 1.0 and 1.1 | RS485 Rev 1.1 |
| :--- | :--- | :--- |
| 1 | `VIN` | `VIN` |
| 2 | `GND` | `GND` |
| 3 | not connected | not connected |
| 4 | adapter RX, from the unit's TX | bus `P` (A) |
| 5 | adapter TX, to the unit's RX | bus `N` (B) |

The factory pads on the back changed, so a Rev 1.0 fixture does not fit. They are at the same positions on both Rev 1.1 boards:

| Pads | 1 | 2 | 3 | 4 | 5 | 6 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| Rev 1.0 `J1` (1x6) | `IO0` | 3.3 V | `GND` | `RX0` | `TX0` | `EN` |
| Rev 1.1 `J1` (2x3) | `GND` | 3.3 V | `IO0` | `EN` | `TX0` | `RX0` |
| Rev 1.1 `J2` (1x2) | `VIN` | `GND` | | | | |
| Rev 1.1 `J3` (1x2), UART | adapter TX | adapter RX | | | | |
| Rev 1.1 `J3` (1x2), RS485 | `N` | `P` | | | | |

## 3. UART Rev 1.1 bus circuit

**Transmit.** `IO17` drives one 2N7002 (Q2) through 470R. The line has a 2.2k pull-up to 3.3 V, a 15 V TVS and a series resistor.

- One transistor, so the line is the inverse of the pin: the UART's TX signal must be inverted.
- A 100k pull-down keeps Q2 off during reset, so the line idles high, which is correct.
- With a non-inverted UART, the idle pin (high) holds the unit's receive line **low all the time**.
- The line is pulled to 3.3 V, not driven to 5 V. The same holds for Rev 1.0, with a weaker 10k pull-up.

**Receive.** The line goes through 2.2k to a node clamped by a BAV99 (0 V to 3.3 V, plus a diode drop), which drives the gate of a
second 2N7002 (Q3). Its drain is `IO16`, with a 4.7k pull-up.

- One transistor again: the UART's RX signal must be inverted.
- **With no cable the node falls to 0 V** through the 200k divider. After inversion the UART sees a permanent break, not an idle line.

**Pull-up enable, `IO2`.** High connects a pull-up of 10k through a Schottky diode (D5) to the receive node, for a unit whose
output only pulls low, or to hold the line idle with no cable. Low or floating: no pull-up. The diode also keeps the unit's voltage away from
`IO2`, which is a strapping pin that must not be high when entering serial download.

**Line level sense, `IO33`.** Half the voltage of the receive node (*calculated*):

| Line | Pull-up off | Pull-up on |
| :--- | :--- | :--- |
| No cable | 0 V | about 1.5 V |
| Unit idle at 5 V | about 2.0 V (clamped) | about 2.0 V |
| Unit idle at 3.3 V | about 1.6 V | about 1.6 V |

With the pull-up off, a pin near 0 V for longer than a frame means no cable, an unpowered unit, or a unit that needs the pull-up.
Rev 1.0 cannot tell a missing cable from a silent unit this way.

## 4. RS485 Rev 1.1 bus circuit

An SP3485 transceiver, 3.3 V, half duplex. `RO` goes to `IO16` and `DI` to `IO17`, 33R in series. **Nothing is inverted.**

- **Direction.** `DE` and `/RE` are tied together on `IO15`. A 10k pull-down holds the board in receive during reset, so it cannot disturb
  the bus. The firmware must raise `IO15` while sending and drop it right after the last stop bit.
- **No echo.** The receiver is off while sending, and a 10k pull-up keeps `IO16` at idle.
- **Termination.** 120R between A and B, always fitted.
- **Protection.** PSM712 TVS, 10R in series with each line.
- **Bias.** Two 560R positions (R16, R17), not fitted. See section 5.

**`IO15` is a strapping pin.** The pull-down holds it low at reset, which **silences the ESP32 ROM boot messages** on the console
(`rst:0x1 (POWERON_RESET),boot:0x13 ...`). Flashing is not affected. Tools that wait for that line see nothing on this board; the
firmware's own output, `[OPENHVAC:BOOT]` included, comes later and is not affected.

## 5. Problems in the design files

To settle before ordering boards. Most important first.

| # | Board | Finding | Effect | Proposal |
| :--- | :--- | :--- | :--- | :--- |
| 1 | RS485 | The bias positions are the wrong way round: R16 pulls A to `GND`, R17 pulls B to 3.3 V | Fitted as drawn, the idle bus reads as a permanent break. Harmless while unfitted, useless when needed | A to 3.3 V, B to `GND` |
| 2 | RS485 | 120R fitted and no bias | When nobody drives the bus, A and B are equal and the receiver output is undefined (its threshold is +/-200 mV): noise between frames, unless the unit biases the bus | Correct #1, then measure the idle bus of a real Hisense unit before choosing what to fit |
| 3 | UART | R18 (receive pull-up) is 10k in the schematic and 2.2k on the PCB | With 2.2k, a unit that only pulls low leaves about 1.5 V on the gate of Q3 (0.6 V with 10k), and Q3 may not switch off (*calculated*) | Keep 10k, update the PCB |
| 4 | UART | R16 (transmit series) is 100R in the schematic and 47R on the PCB | Small; the parts list depends on which file it comes from | Choose one, update the other |
| 5 | RS485 | On the PCB the unit connector is named `J1`, the same as the factory pads; the schematic calls it `U1` | The copper is right, but the parts and placement files get two `J1` | Rename to `U1` |
| 6 | RS485 | The title block says Rev 1.0; the folder says 1.1 | Wrong revision on the drawing | 1.1 |
| 7 | RS485 | The published PDF is the Rev 1.0 drawing (the UART PDF was exported again on 2026-12-24) | Readers see the wrong circuit | Export it again |

## 6. What the firmware lacks

**Already in place:** a Rev 1.1 board is refused the HVAC bus. No bus pin is connected, the HVAC library does not run, the
supply is not measured, and the unit stays online for updates
([which board may use the bus](../07-hardware-and-factory.md#which-board-may-use-the-bus)). Support is switched on per profile
(`hvac_bus_supported` in `board_variants.h`; the RS485 flag also has its own rule in `evaluate_hvac_bus()`). The identity is
now read before the UART gets its pins, in the `uart_set_pin` wrapper.

One image has to run on all three boards ([identity](../indepth/hardware_identity_and_provisioning.md)), so pins that YAML fixes at
build time today must follow the board found at boot. The Rev 1.1 profile in the code is a placeholder from before the design: replace
it, there are no boards to stay compatible with.

| Topic | Today | Needed |
| :--- | :--- | :--- |
| Board profile 1.1 (`board_variants.h`) | input sense on `IO36`, LED on `IO2` | `IO32`, `IO13`; a second voltage sense (`IO34`) |
| Status LED | `IO2`, fixed in `yaml/board/esp32_4mb.yaml` and used by `openhvac_core.cpp` and the provisioning halt. On UART Rev 1.1 `IO2` is the receive pull-up enable, so the LED blinking switches the pull-up, also while the bus is off | the pin of the profile; `IO2` handled as the pull-up on UART Rev 1.1 |
| Bus polarity | only from a recipe (`hvac_config.cpp` sets the UART inversion from it) | from the board: inverted on UART Rev 1.1. A recipe's inversion must be combined with it, not replace it |
| Start order | the identity is read in the `uart_set_pin` wrapper, before the pins are connected | set the board's polarity there too, before the pins are connected |
| Direction pin | not driven | `IO15` on RS485. ESPHome's `uart` has `flow_control_pin` (ESP-IDF RS485 half duplex mode), but it is fixed at build time |
| RX pull-up and level sense | not known | `IO2` and `IO33` on UART Rev 1.1: when to enable the pull-up, and a real "no cable" state |
| Pin protection (`uart_sandbox.cpp`) | protects the Rev 1.0 pins | the pins of the board in use |

## 7. Telling the boards apart

Both boards are revision 1.1. The identity already has what is needed: the revision, plus the hardware flag `rs485_transceiver` (bit 1)
on the RS485 board. The factory writes both into `factory_data` and the eFuse.

| Board | `pcb_rev` | Flags |
| :--- | :--- | :--- |
| UART Rev 1.0 | 1.0 | `external_antenna` |
| UART Rev 1.1 | 1.1 | `external_antenna` |
| RS485 Rev 1.1 | 1.1 | `external_antenna`, `rs485_transceiver` |

Today the firmware tells them apart only in the reason it reports: both are refused. The inversion of UART Rev 1.1 follows from the revision (1.1 without `rs485_transceiver`); `inverting_shifter` (bit 0) stays unset.
`data/hardware_variants.json` has no RS485 entry yet.
