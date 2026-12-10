# Vendored from ergohaven/ergohaven-zmk (boards/arm/ergohaven, MIT),
# board "Ergohaven E73 2G4M08S1C" used by the Qube dongle.
zephyr_library()
zephyr_library_sources(pinmux.c)
zephyr_library_include_directories(${ZEPHYR_BASE}/drivers)