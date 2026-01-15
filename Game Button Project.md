
# Bluetooth LE Game Buttons

- [Bluetooth LE Game Buttons](#bluetooth-le-game-buttons)
  - [Overview](#overview)
    - [Timer Role](#timer-role)
    - [Fastes Finger Role](#fastes-finger-role)
      - [Press payload](#press-payload)
    - [Button](#button)
  - [Phone App](#phone-app)
  - [Development Environement](#development-environement)
    - [IDE](#ide)
    - [Firmware Tools](#firmware-tools)
      - [Toolchain Path](#toolchain-path)
      - [West Path](#west-path)
  - [Hardware](#hardware)
    - [IO Configuration](#io-configuration)
    - [Power Cycle](#power-cycle)
    - [Low Frequency Clock](#low-frequency-clock)
    - [USB Connectivity](#usb-connectivity)
    - [LED Strip](#led-strip)
      - [Power consumption](#power-consumption)
  - [Bluetooth LE](#bluetooth-le)
    - [UUIDs](#uuids)
    - [Characteristics](#characteristics)
  - [Development Cycle](#development-cycle)
    - [Phase 1](#phase-1)
      - [Stage 1. Centeral referee and single button.](#stage-1-centeral-referee-and-single-button)
      - [Stage 2. Central referee with multiple buttons - two for testing](#stage-2-central-referee-with-multiple-buttons---two-for-testing)
      - [Stage 3. Set and use a timer](#stage-3-set-and-use-a-timer)
    - [Phase 2](#phase-2)
      - [Stage 1. Implement LED strip](#stage-1-implement-led-strip)
      - [Stage 2. Implement Audio Effect](#stage-2-implement-audio-effect)
      - [Stage 3. Measure Battery Voltage](#stage-3-measure-battery-voltage)


## Overview

The game buttons are intended to be flexible in their use, though they will be primarily be used in a timer or "fastest finger" role. The buttons will interact with a BLE phone application.  The phone app will provide a friendly method for setting timers, setting the number of buttons, asigning an identiy to buttons, keeping score and configuring behaviour.

### Timer Role

When in timer role, a button will behave as an individule.  The user will press the button to initiate the timer, then undertake whatever task the game requires. When the task is complete the user pressess the button again to stop the timer.  Sound and lighting effects will be applied to add tension to the game as the timer counts down.  Different sound and lighting effects will be produced depending on the users success or failure to complete the task in the time value.

### Fastes Finger Role

One of the buttons adopts the role of a central and acts as a referee.  Other buttons advertises a custom 128-bit GATT service (Game Button service UUID).

- Exposes GATT characteristics:
  - **PRESS**: Notify
  - **TIME_SYNC**: Write Without Response + Notify (used by referee to estimate per-button clock offset)
- When the contestant presses the board button a press notification to the connected referee.

The central/referee will proclaim the winner by lighting its LED pixel strip the colour of the winners coloured arcade button - or similar.

The number of buttons/contestants will be set in a BLE contestants Characteristic via the phone app.



#### Press payload

- `button_id` (uint8): contestant ID (set at build time)
- `seq` (uint16, little-endian): incrementing press counter
- `uptime_ms` (uint32, little-endian): `k_uptime_get_32()` timestamp at press time

### Button

Buttons are battery powered, Bluetooth LE enabled devices.  They are fitted with;

1. an arcade style coloured button intended to be pressed by a user, either to initate or stop an effect.
2. a LED to illuminate the button when desired.
3. a string of LED pixels, WS2812B or similar for lighting effects.
4. a speaker for audio effects.

## Phone App

The phone app will  be developed independantly using Visual Studio and .NET MAUI

## Development Environement

### IDE

Visual Studio Code

### Firmware Tools

nRF Connect Toolchain and SDK V3.2.1

The nRF Connect extension in vscode uses nRF Terminal for command line and GUI build/flash.  The path to the last used toolchain version in held within the nRF Terminal environment.  When using powershell or other command line tool, the nRF Toolchain path is NOT in the Windows sytem path. See [Toolchain Path](#toolchain-path) and [West Path](#west-path) for paths.

#### Toolchain Path
C:\ncs\toolchains\66cdf9b75e\

#### West Path
C:\ncs\toolchains\66cdf9b75e\opt\bin\Scripts

## Hardware

The solution will utilise nRF52840 series devices, most likely RAYTAC MDBT50Q for deployment, with development potentially ocurring on RAYTAC MDBT50Q break-out, nRF52840 Dongle and nRF52840DK

### IO Configuration

| **Function**     | **I/O Type** | **Direction** | **Active State** | **Pin** | **Comments**                                 |
| :--------------- | :----------- | :------------ | :--------------- | :------ | :------------------------------------------- |
| On/off Button    | Digital IO   | In            | Low              | P1.05   |                                              |
| Power Enable     | Digital IO   | Out           | Low              | p1.03   |                                              |
| Arcade Button    | Digital IO   | In            | Low              | P1.04   |                                              |
| Button LED       | PWM          | Out           | Low              | P1.06   |                                              |
| Battery Level    | Analog       | In            |                  | P0.29   |                                              |
| Buzzer           | PWM          | Out           |                  | P0.03   |                                              |
| LED Strip Enable | Digital IO   | Out           | High             | P1.02   |                                              |
| LED Strip Data   | SPI          | Out           |                  | P0.29   | &spi1    compatible = "worldsemi,ws2812-spi" |

### Power Cycle

When the On/off button is pressed the nRF52840 is powered up as long a the button is held in the on position. Once the device is sufficiently initalized Main.c must latch the powered on state by setting Power Enable to active low.

After the power has been latched and sufficent time allowed for the user to release the on/off button, the state of the on/off button need to be monitored. If the button is in a high state, the button is not pressed and no action is required.  If the button is in a low state, the device needs to be turned off.  After a suitable debounce period and any shutdown activities are complete, Power Enable is set to high and power to the device will be removed.

### Low Frequency Clock

The hardware is fitted with a 32.768kHz clock

### USB Connectivity

The game button is fitted with a USB-C receptical for battery charging and USB communications

For development and debug purposes zepher console CDC ACM will be used for the RAYTAC MDBT50Q break-out. 

### LED Strip

A WS2812B compatible LED pixel strip controlled via the SPI1 interface provides a range of visual effects associated with a range of game circumstances.

#### Power consumption

The game button is battery powered so power conservation is important.  A WS2812B strip will consume energy proportional to the number of pixel, even when no pixels are illuminated.  To eliminate this latent energy consumption power is removed from the strip whenever illumination is not required.  The program is required to activate (active high) the LED Strip Enable gpio pin before a LED strip event and disable the pin at the completion of the event.

## Bluetooth LE

### UUIDs


Service UUID  80370000-c9a4-4eba-8199-4156c55b18f2
Characteristic 1 80370001-c9a4-4eba-8199-4156c55b18f2
Characteristic 2 80370002-c9a4-4eba-8199-4156c55b18f2
Characteristic 3 80370003-c9a4-4eba-8199-4156c55b18f2 (reserved / planned)
Characteristic 4 80370004-c9a4-4eba-8199-4156c55b18f2 (reserved / planned)
Characteristic 5 80370005-c9a4-4eba-8199-4156c55b18f2 (reserved / planned)
Characteristic 6 80370006-c9a4-4eba-8199-4156c55b18f2 (reserved / planned)

### Characteristics

Press - Notify
Time Sync - Write Without Response + Notify (used by referee to estimate per-button clock offset for fairness)
Contestants   Number of contestants. Used by referee (planned)
Timer         countdown value in seconds (planned)
Battery       Battery voltage level (planned)

## Development Cycle

The application will be developed by phases in stages

### Phase 1

Proof of concempt and core functionality developement.

#### Stage 1. Centeral referee and single button.

  This stage provides proof of concept, varifying that the button press is detected by the referee and the press payload is as expected.

  The role of referee will be installed on a RAYTAC MDBT50Q break-out with Zephyr console over USB (CDC ACM) configured for debug purposes.
  The role of button will be installed on a nRF52840-DK
  nRF Connect scanner will be used to act in the phone app role if required.

  **Build/flash (current workspace)**

  - Referee (central) on RAYTAC MDBT50Q breakout:
    - `west build -b raytac_mdbt50q_db_40/nrf52840 -d build_referee -p auto -- -DEXTRA_CONF_FILE=conf/referee.conf`
    - `west flash -d build_referee`
  - Button (peripheral) on nRF52840 DK:
    - `west build -b nrf52840dk/nrf52840 -d build_button -p auto -- -DEXTRA_CONF_FILE=conf/button.conf`
    - `west flash -d build_button`

  **Expected behaviour**
  - Referee scans, connects, discovers the Game Button service, subscribes to PRESS notifications, and prints PRESS (id/seq/uptime_ms) to its Zephyr console over USB CDC ACM.
  - Button advertises the Game Button service and sends a PRESS notification when SW0 is pressed. Button logging is via RTT.

  **Status (achieved 2026-01-09)**
  - End-to-end Button → Referee press notifications working reliably.
  - Referee remains subscribed (no immediate unsubscribe).
  - Button resumes advertising after disconnect.

  **Implementation notes**
  - The Button advertises the 128-bit Game Button service UUID in the advertising payload (`UUID128_ALL`).
  - The Referee matches the UUID in scan reports, connects, discovers the service, discovers the PRESS characteristic, discovers the CCC descriptor, then subscribes.
  - Advertising restart is deferred (work item + retry) to avoid transient `-ENOMEM` immediately after disconnect.
  - Logging/console: Referee uses USB CDC ACM; Button uses RTT to avoid UART/DTR blocking.

#### Stage 2. Central referee with multiple buttons - two for testing

  Confirm the ability to connect to multiple buttons, identify buttons and fairly identify the first button pressed (fastest finger).

  **Status (achieved 2026-01-15)**
  - Referee connects to two button peripherals concurrently.
  - Referee subscribes to PRESS and TIME_SYNC.
  - Referee uses TIME_SYNC to estimate per-button clock offset and compares presses using estimated referee-time (`est_ref_ms`).
  - Close presses can be treated as a tie (configurable threshold).
  - After a WINNER/TIE is declared, a lockout prevents late presses from starting a new contest.

  **Contest rules (referee)**
  - Decision window: `CONFIG_GAME_BUTTON_DECISION_WINDOW_MS`
  - Tie threshold: `CONFIG_GAME_BUTTON_TIE_THRESHOLD_MS`
  - Post-result lockout: `CONFIG_GAME_BUTTON_LOCKOUT_MS`

  **Build/flash (current workspace build dirs)**
  - Referee (central) on RAYTAC MDBT50Q breakout:
    - `west build -b raytac_mdbt50q_db_40/nrf52840 -d build_referee -p auto -- -DEXTRA_CONF_FILE=conf/referee.conf`
    - `west flash -d build_referee`
  - Button RED (peripheral) on nRF52840 DK:
    - `west build -b nrf52840dk/nrf52840 -d build_button_red_nrf52840dk -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_red.conf"`
    - `west flash -d build_button_red_nrf52840dk`
  - Button BLUE (peripheral) on Holyiot 18010:
    - `west build -b holyiot_18010/nrf52840 -d build_button_blue_holyiot -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_blue.conf"`
    - `west flash -d build_button_blue_holyiot`

#### Stage 3. Set and use a timer

  Set a countdown timer via phone app.
  Start the timer buy pressing the arcade button.  Stop the countdown by pressing the button again before the countdown expires.  If the button is not pressed before the coundown expires, the button LED is illuminated for three seconds.

### Phase 2

Development of visual and audio effects on the buttons.

#### Stage 1. Implement LED strip

#### Stage 2. Implement Audio Effect

#### Stage 3. Measure Battery Voltage
  