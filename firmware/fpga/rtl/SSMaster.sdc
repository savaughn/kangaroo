
#**************************************************************
# Create Clock
#**************************************************************

derive_pll_clocks -create_base_clocks

create_clock -name {ST_ALE} -period 10.000 [get_ports {ST_ALE}]

#**************************************************************
# Static configuration
#**************************************************************

# st_reg_sdram (SDRAM type and refresh count) is written once by the MCU at
# start-up. Later writes to the same register (SPI flash bit-banging) write
# the same value back, so its fan-out into the SDRAM address map never
# toggles during operation.
set_false_path -from [get_registers {st_reg_sdram[*]}]
