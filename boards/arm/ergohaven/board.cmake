# Vendored from ergohaven/ergohaven-zmk (boards/arm/ergohaven, MIT),
# board "Ergohaven E73 2G4M08S1C" used by the Qube dongle.
# SPDX-License-Identifier: MIT

board_runner_args(nrfjprog "--nrf-family=NRF52" "--softreset")
include(${ZEPHYR_BASE}/boards/common/uf2.board.cmake)
include(${ZEPHYR_BASE}/boards/common/nrfjprog.board.cmake)
