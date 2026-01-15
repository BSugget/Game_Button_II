Bluetooth LE Game Button (Zephyr / nRF Connect SDK)
===============================================

This workspace contains Phase 1 / Stage 2 of the “Game Button” project:

- Button role (BLE peripheral): advertises a custom 128-bit GATT service and notifies on press.
- Referee role (BLE central): scans for that service, connects to multiple buttons, discovers GATT, subscribes, and prints press events.

Stage 2 adds:

- Two concurrent button connections.
- Human-friendly identities (RED/BLUE) via config fragments.
- A TIME_SYNC characteristic used to estimate each button’s clock offset so “fastest finger” decisions are fairer than notification-arrival order.
- Contest rules: short decision window, optional tie threshold, and post-result lockout.

Both roles are built from the same codebase and selected via Kconfig overlay:

- conf/button.conf
- conf/referee.conf

Documentation
*************

See the project notes in Game Button Project.md (Phase 1 → Stage 2).

Quick build (examples)
**********************

Referee (central) on Raytac MDBT50Q breakout::

  west build -b raytac_mdbt50q_db_40/nrf52840 -d build_referee -p auto -- -DEXTRA_CONF_FILE=conf/referee.conf
  west flash -d build_referee

Button (peripheral) on nRF52840 DK::

  west build -b nrf52840dk/nrf52840 -d build_button_red_nrf52840dk -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_red.conf"
  west flash -d build_button_red_nrf52840dk

Phase 1 / Stage 2 (two distinct buttons)
***************************************

Build two button firmwares with different identities (ID + device name) by
adding an additional config fragment:

Button #1 (RED)::

  west build -b <your_button_board> -d build_button_red -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_red.conf"

Button #2 (BLUE)::

  west build -b <your_button_board> -d build_button_blue -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_blue.conf"

Referee (connects to 2 buttons)::

  west build -b <your_referee_board> -d build_referee -p auto -- -DEXTRA_CONF_FILE=conf/referee.conf

Notes
*****

- In a very close press, notification arrival order can be unfair due to radio + scheduling jitter.
- The Referee implements a simple NTP-style time sync per connected button and uses that estimate
  to pick a winner inside a short decision window.

Key referee Kconfig knobs
*************************

- ``CONFIG_GAME_BUTTON_TIME_SYNC_PERIOD_MS``: how often the Referee sends TIME_SYNC.
- ``CONFIG_GAME_BUTTON_DECISION_WINDOW_MS``: how long after the first press the Referee waits for other near-simultaneous presses.
- ``CONFIG_GAME_BUTTON_TIE_THRESHOLD_MS``: if the estimated referee-time difference is <= this threshold, the result is treated as a tie.
- ``CONFIG_GAME_BUTTON_LOCKOUT_MS``: ignore new presses for this long after declaring a WINNER/TIE.
