Bluetooth LE Game Button (Zephyr / nRF Connect SDK)
===============================================

This workspace contains Phase 1 / Stage 1 of the “Game Button” project:

- Button role (BLE peripheral): advertises a custom 128-bit GATT service and notifies on press.
- Referee role (BLE central): scans for that service, connects, discovers GATT, subscribes, and prints press events.

Both roles are built from the same codebase and selected via Kconfig overlay:

- conf/button.conf
- conf/referee.conf

Documentation
*************

See the project notes in Game Button Project.md (Phase 1 → Stage 1).

Quick build (examples)
**********************

Referee (central) on Raytac MDBT50Q breakout::

  west build -b raytac_mdbt50q_db_40n -d build_referee -p auto -- -DEXTRA_CONF_FILE=conf/referee.conf
  west flash -d build_referee

Button (peripheral) on nRF52840 DK::

  west build -b nrf52840dk/nrf52840 -d build_button -p auto -- -DEXTRA_CONF_FILE=conf/button.conf
  west flash -d build_button

Phase 1 / Stage 2 (two distinct buttons)
***************************************

Build two button firmwares with different identities (ID + device name) by
adding an additional config fragment:

Button #1::

  west build -b <your_button_board> -d build_button_red -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_red.conf"

Button #2::

  west build -b <your_button_board> -d build_button_blue -p auto -- -DEXTRA_CONF_FILE="conf/button.conf;conf/button_blue.conf"

Referee (connects to 2 buttons)::

  west build -b <your_referee_board> -d build_referee -p auto -- -DEXTRA_CONF_FILE=conf/referee.conf
