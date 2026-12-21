# MSpa Wi-Fi for Home Assistant · Tekapo edition

Control an MSpa Tekapo from Home Assistant and keep using the **FILTER** button on the wired remote. An ESP32-C3 sits between the remote and the control box, reads their serial messages, and runs an ESPHome thermostat and flow monitor locally.

This fork builds on [Johannes Carlsson’s mspa-wifi](https://github.com/johannesc/mspa-wifi). The original project documents an Aurora Urban U-AU062 with an ESP32-S2. This guide covers the **Tekapo with a Tenstar ESP32-C3 Super Mini**. Other models and board revisions may use different pinouts or commands.

> [!WARNING]
> This is an experimental modification to a mains-powered appliance used around water. The ESP can change or block commands from the original remote. Keep all factory protections intact. Software cannot guarantee that the pump or heater has actually stopped. Never run the spa empty or block the water path to test the flow monitor.

## What you can control

| Function | Home Assistant | Wired remote |
| --- | --- | --- |
| Filter pump | **Filter Pump** switch | **FILTER** starts and stops the pump |
| Water temperature | **Temperature** sensor | Original display |
| Target temperature | **Target Temperature** or **Pool Controller**, 10–40 °C in whole degrees | Changes update both controls in Home Assistant |
| Heating | **Pool Controller** in Heat mode or the **Heater** switch | The remote cannot switch the heater directly |
| Air bubbles | **Bubble** switch, independent of the filter pump | Any nonzero speed counts as on |
| UVC and ozone | Separate switches, subject to flow checks | Changes are accepted subject to the same checks, where fitted |
| Flow monitoring | **Flow In**, **Flow Out**, **Flow Error**, **Flow Data Error** | The remote retains its own F1 indication |

The Tekapo configuration omits Jet and Inflate. Bubble turns off after five minutes and ozone after two hours. The switches show the commands the ESP sent. They do not confirm motor operation or relay position.

### Sharing the pump with the remote

The remote periodically repeats its local state. The ESP acts on **changes** to that state. For example, if you start the pump in Home Assistant, repeated OFF messages from an idle remote will no longer stop it.

- After an ESP restart or fault reset, leave FILTER off until the ESP receives an OFF message. This prevents a repeated ON message from restarting the pump. The log shows `Handteil Filter bereit (AUS empfangen)` when the remote is ready.
- If Home Assistant started the pump while the remote still shows OFF, you may need to switch FILTER on and then off at the remote to stop it. Check the actual pump state before pressing the button.
- If Home Assistant stops the pump while the remote still expects flow, the remote may show **F1**. The display can also retain an older target temperature after a change in Home Assistant.

### Heating and temperature control

For automatic heating, select **Heat** on **Pool Controller** and set the target. ESPHome compares the measured water temperature with the target and switches the heater locally. The thermostat uses a 10-second minimum heating run time, minimum heating off time, and minimum idle time. Flow interlocks can stop heating immediately.

The **Heater** switch requests heat directly. Use **Pool Controller** for temperature regulation. The ESP also sends the target to the control box. Whether the original box independently regulates temperature remains unconfirmed.

## Flow monitoring and recovery

A heating, UVC, or ozone request starts the filter pump first. The ESP waits for a new, checksum-valid flow report after pump start before enabling those outputs. A report received while the pump was off cannot release them.

| Condition | ESP response |
| --- | --- |
| Filter pump off | Both flow bits may be off indefinitely. Bubble can run on its own. |
| Pump starts | A 15-second window begins. Repeated ON commands do not extend it. |
| Either flow bit is on | Flow is accepted. Pending requests can resume. |
| Both bits go off during operation | Heater, UVC, and ozone switch off immediately. A new 15-second window begins. |
| Both bits stay off through the window with regular reports | The ESP sends OFF to all five outputs, turns the thermostat off, and sets **Flow Error**. |
| Flow reports stop | After 3 seconds without valid reports, the ESP blocks heating, UVC, and ozone. An unresolved reporting gap at the 15-second deadline causes a full shutdown with **Flow Data Error**. |

**Either active bit is sufficient.** A switch stuck on could conceal a loss of circulation. These two bits do not establish that the spa contains enough water. The 15-second interval is a software setting, not a safe dry-running time.

During a fault, the ESP blocks starts and repeats all OFF commands once per second. The fault survives a reboot. The remote’s F1 indication and the ESP’s fault sensors are independent.

### Reset a fault

1. Check the water level, filter, water path, and pump. For **Flow Data Error**, also check the serial connection. Disconnect power before hardware work.
2. Correct the cause and disable automations that might restart the spa.
3. Press **Reset Error** in Home Assistant. The ESP requires a valid flow report less than three seconds old. Both bits may be off while the pump is stopped.
4. The reset leaves all outputs off. Start the filter pump deliberately and verify circulation before enabling heat. The remote must report OFF for each affected function before a new ON is accepted.

## Hardware and wiring

This build uses an ESP32-C3 Super Mini, a USB data cable for initial programming, and two UART channels. Use suitable connectors, insulation, and strain relief. A removable inline adapter makes it easier to restore the original wiring.

Disconnect mains power and USB before modifying the wiring. Verify the low-voltage supply, isolation, and available current on your own hardware. Do not connect a PC or USB supply to a powered spa circuit without verifying isolation and power routing. If you cannot verify these conditions or restore the enclosure seals, stop and consult a qualified technician.

### ESP32-C3 pin assignment

Insert the ESP **inline** on both data lines. Separate each original transmitter from its receiver so the ESP can receive each message and transmit the resulting command. Avoid connecting two outputs together.

| Signal direction | From | ESP32-C3 input | ESP32-C3 output | To |
| --- | --- | --- | --- | --- |
| Box → remote | Box TX | GPIO4 (RX) | GPIO5 (TX) | Remote RX |
| Remote → box | Remote TX | GPIO6 (RX) | GPIO7 (TX) | Box RX |

The low-voltage UART interfaces need a common signal ground. Identify signals by direction. Wire colors vary between builds.

**Protect both RX inputs.** [Espressif specifies a GPIO voltage tolerance of 3.6 V](https://docs.espressif.com/projects/esp-faq/en/latest/hardware-related/hardware-design.html). A single series resistor does not set the input voltage. For a verified 5 V push-pull transmitter, one example divider per input is:

- Connect **1 kΩ** between the source TX and the ESP RX pin.
- Connect **1.8 kΩ** between that same RX pin and signal ground.
- Repeat for the other RX pin. With a 5 V input and negligible input current, each divider produces about **3.21 V** and draws **1.79 mA** while high.

Verify the actual signal levels under load. Check that the remote and box reliably recognize 3.3 V from the ESP outputs as high. Use appropriate level translation if required. The original S2 wiring diagram is historical reference only.

## Install ESPHome

Use the **`tekapo/` folder from this fork**. Keep the entire folder next to your device YAML file, including `tekapo/steuerung.yaml` and all files in `tekapo/components/mspa_wifi/`. The package loads the local component using that path. The original upstream configuration has different control behavior.

### ESPHome Device Builder

1. Create an ESP32-C3 device or back up your existing configuration. Copy the complete `tekapo/` folder into the ESPHome configuration directory.
2. If you already have a working device YAML, keep your board, network, API, OTA, and logger settings. Add the `packages` entry below. Remove duplicate UART and MSpa definitions from the main file.
3. For a new device with ESPHome 2026.12.1, use this example as `mspa.yaml`. Keep your credentials in `secrets.yaml`.

```yaml
esphome:
  name: mspa
  friendly_name: MSpa

esp32:
  variant: esp32c3
  framework:
    type: esp-idf

logger:
  hardware_uart: USB_SERIAL_JTAG

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  reboot_timeout: 0s

api:
  encryption:
    key: !secret mspa_api_key
  reboot_timeout: 0s

ota:
  - platform: esphome
    encryption: {}

packages:
  tekapo: !include tekapo/steuerung.yaml
```

Define `wifi_ssid`, `wifi_password`, and `mspa_api_key` in your private `secrets.yaml`. Generate a unique [API key](https://esphome.io/components/api/) with `openssl rand -base64 32`. The [encrypted OTA configuration](https://esphome.io/components/ota/esphome/) uses the same key. Keep secrets and compiled firmware out of public commits.

The example disables automatic reboots caused by loss of Wi-Fi or an API client. Local control continues without Home Assistant. Clearing a latched error using **Reset Error** requires access to the ESPHome button. This example does not enable a browser interface.

Validate the configuration and select **Install**. Flash the board over USB while disconnected from the spa. For subsequent OTA updates, turn off the thermostat and all outputs first.

### Command line

From the directory containing `mspa.yaml`, `secrets.yaml`, and `tekapo/`, run these commands in a Python virtual environment:

```sh
python -m pip install esphome
esphome config mspa.yaml
esphome run mspa.yaml
```

See the [ESPHome command-line guide](https://esphome.io/guides/getting_started_command_line/) for setup details.

### First run

In Home Assistant, go to **Settings → Devices & services** and configure the discovered ESPHome device. If needed, add the [ESPHome integration](https://www.home-assistant.io/integrations/esphome/) manually using the device IP address and API encryption key.

With the spa filled to the manufacturer’s specified level and the enclosure secured, verify that outputs start off. Check the reported water temperature, wait for the remote’s FILTER OFF message, and test the pump under supervision. Confirm actual water circulation and check both flow sensors before testing heating.

## UART protocol

The two links use **9600 baud, 8N1**. A frame contains four bytes. The last byte is the low eight bits of the sum of the first three.

| Byte | Meaning | Example |
| --- | --- | --- |
| 0 | Start marker | `A5` |
| 1 | Command | `06` |
| 2 | Value | `1C` |
| 3 | Checksum | `C7` |

For example, `A5 06 1C C7` reports 14.0 °C. The temperature report uses half-degree units, while the target uses whole degrees.

| Command | Direction | Meaning |
| --- | --- | --- |
| `01` | Remote → box | Heater request, overridden by the ESP |
| `02` | Remote → box | Filter pump, e.g. `A5 02 01 A8` for ON |
| `03` | Remote → box | Bubble level, mapped to off/on |
| `04` | Remote → box | Target temperature, e.g. `A5 04 23 CC` for 35 °C |
| `06` | Box → remote | Water temperature, typically once per second |
| `08` | Box → remote | Flow report, bit 0 = Flow In, bit 1 = Flow Out |
| `0B` | Both | Timer query and response |
| `0E` | Remote → box | Ozone |
| `10` / `15` | Remote → box | UVC depends on the revision. The Tekapo package uses `0x10`. Upstream Aurora captures show `0x15`. |

The ESP evaluates the raw flow bits before forwarding a report. When the remote believes the pump is off, the ESP can send it a zero-flow report to avoid a spurious F1 indication. The component also suppresses box report `0x18`. This is why a trace taken at the remote can differ from one taken at the box.

## Original Aurora hardware and captures

The following archive comes from [the upstream project](https://github.com/johannesc/mspa-wifi). It describes the Aurora U-AU062 and its ESP32-S2 installation. The tested Tekapo remote uses a PIC16F723A with a different display layout and a five-pad J2 programming header. Do not transfer the Aurora header numbering to the Tekapo.

[Original Home Assistant screenshot](./images/mspa-wifi-in-ha.png) · [Original S2 diagram](./images/block-schematic.png) · [Modified remote, back](./images/remote-control-back-modified.jpg) · [Modified remote, front](./images/remote-control-front-modified.jpg)

<details>
<summary>Aurora circuit boards, connector pinout and programming header</summary>

### Control Box
The control board inside the control box:
![image](./images/control-box-pcb.jpg)

The microcontroller is a PIC16F723A:

![image](./images/control-box-pcb-pic16f723a.jpg)

The connector to the remote control can be seen in the upper right corner. The pinout:

| Color | Description                        |
|-------|------------------------------------|
| White | GND                                |
| Green | Tx (control box to remote control) |
| Black | Rx (remote control to control box) |
| Red   | +5v                                |

### Remote Control

![image](./images/remote-control-front.jpg)
![image](./images/remote-control-back.jpg)

The microcontroller is a PIC16F723A. The chip at the top is a TM1620 (LED driver).

Unmounted Pin Header

| Pin #   | Description                        |
|---------|------------------------------------|
| 1 (top) | PIC16F723A Pin #1 (/MCLR)          |
| 2       | PIC16F723A Pin #19 (VDD)           |
| 3       | GND                                |
| 4       | PIC16F723A Pin #28 (ICSPDAT)       |
| 5       | PIC16F723A Pin #27 (ICSPCLK)       |
| 6       | NC?                                |

</details>

<details>
<summary>Original UART captures and decoder</summary>

See [the Python decoder](./scripts/mspa_decoder.py) for the original decoding example.

![Captured startup communication](./images/saleae-startup.png)

#### From Remote

    Timestamp: Data
    0.30: A5 03 00 A8
    1.81: A5 0D 00 B2
    3.31: A5 0E 00 B3
    4.81: A5 15 00 BA
    4.91: A5 01 00 A6
    6.31: A5 02 00 A7

    Press - one time (temp at 40 degrees)
    110.67: A5 16 00 BB
    110.67: A5 04 28 D1

    Press - until 35 degrees:
    173.09: A5 04 23 CC

    Heater On:
    A5 02 01 A8
    A5 16 00 BB

    Filter On:
    A5 02 01 A8
    A5 16 00 BB


### Power On Sequence

    /dev/ttyUSB0: 5.46: New Command: A5 09 00 AE: Unknown command A5 09 00 AE
    /dev/ttyUSB0: 5.66: New Command: A5 07 0C B8: Unknown command A5 07 0C B8
    /dev/ttyUSB1: 5.89: New Command: A5 0B 00 B0: Unknown command A5 0B 00 B0
    /dev/ttyUSB1: 5.89: New Command: A5 0A 00 AF: Unknown command A5 0A 00 AF
    /dev/ttyUSB0: 5.89: New Command: A5 0B 86 36: Unknown command A5 0B 86 36
    /dev/ttyUSB0: 5.89: New Command: A5 0A 01 B0: Unknown command A5 0A 01 B0
    /dev/ttyUSB1: 5.90: New Command: A5 11 00 B6: Unknown command A5 11 00 B6
    /dev/ttyUSB0: 5.91: New Command: A5 11 00 B6: Unknown command A5 11 00 B6
    /dev/ttyUSB1: 5.91: New Command: A5 10 00 B5: Unknown command A5 10 00 B5
    /dev/ttyUSB0: 5.92: New Command: A5 10 00 B5: Unknown command A5 10 00 B5
    /dev/ttyUSB0: 6.06: New Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB1: 6.09: New Command: A5 01 00 A6: Heater enabled: False
    /dev/ttyUSB0: 6.87: New Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 7.08: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB1: 7.49: New Command: A5 02 00 A7: Set filter: False
    /dev/ttyUSB0: 7.89: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 8.09: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB0: 8.90: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB1: 8.99: New Command: A5 03 00 A8: Set bubble speed: 0
    /dev/ttyUSB0: 9.11: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB0: 9.92: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 10.12: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB1: 10.50: New Command: A5 0D 00 B2: Unknown command A5 0D 00 B2
    /dev/ttyUSB1: 10.90: New Command: A5 0F 00 B4: Unknown command A5 0F 00 B4
    /dev/ttyUSB0: 10.93: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 11.13: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB0: 11.94: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB1: 12.00: New Command: A5 0E 00 B3: Ozone enabled: False
    /dev/ttyUSB0: 12.15: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB0: 12.96: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 13.16: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB1: 13.51: New Command: A5 15 00 BA: Set UVC: False
    /dev/ttyUSB1: 13.61: Old Command: A5 01 00 A6: Heater enabled: False
    /dev/ttyUSB0: 13.97: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 14.17: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB0: 14.98: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB1: 15.01: Old Command: A5 02 00 A7: Set filter: False
    ....

#### Set Target Temp
    /dev/ttyUSB1: 75.14: Old Command: A5 02 00 A7: Set filter: False
    /dev/ttyUSB1: 75.57: Old Command: A5 01 00 A6: Heater enabled: False
    /dev/ttyUSB1: 75.57: Old Command: A5 02 00 A7: Set filter: False
    /dev/ttyUSB1: 75.57: Old Command: A5 03 00 A8: Set bubble speed: 0
    /dev/ttyUSB1: 75.57: Old Command: A5 0D 00 B2: Unknown command A5 0D 00 B2
    /dev/ttyUSB1: 75.57: Old Command: A5 0E 00 B3: Ozone enabled: False
    /dev/ttyUSB1: 75.57: Old Command: A5 15 00 BA: Set UVC: False
    /dev/ttyUSB1: 75.57: New Command: A5 16 00 BB: Unknown command A5 16 00 BB
    /dev/ttyUSB1: 75.57: New Command: A5 04 25 CE: Set temp: 37 °C
    /dev/ttyUSB0: 75.77: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 75.97: Old Command: A5 06 30 DB: Temp report: 24.0 °C
    /dev/ttyUSB1: 76.65: Old Command: A5 03 00 A8: Set bubble speed: 0
    /dev/ttyUSB0: 76.78: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 76.99: Old Command: A5 06 30 DB: Temp report: 24.0 °C
    /dev/ttyUSB0: 77.80: Old Command: A5 08 00 AD: Flow report: In: False, out: False
    /dev/ttyUSB0: 78.00: Old Command: A5 06 2F DA: Temp report: 23.5 °C
    /dev/ttyUSB1: 78.15: Old Command: A5 0D 00 B2: Unknown command A5 0D 00 B2

</details>

## Testing and credits

The Tekapo setup has been used on one physical spa. The ESP32-C3 configuration was compiled with ESPHome 2026.12.1. Host tests with simulated UART traffic covered remote and Home Assistant pump control, repeated commands, flow loss, missing reports, restart, and manual reset. These checks verify software behavior and outgoing commands. They cannot establish electrical safety or compatibility with every spa revision.

Thanks to Johannes Carlsson for the original hardware investigation, UART captures, decoder, and ESPHome component. This fork retains the [MIT license](./LICENCE.txt).
