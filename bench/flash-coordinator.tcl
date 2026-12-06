init
set words [read_memory 0x1000005c 32 3]
set actual [format "%08x %08x %08x" {*}$words]
if {$actual ne $expected_ficr} {
    error "Connected chip does not match the backed-up round board"
}
halt 1500
wait_halt 1500
flash probe 0
set boot_config [read_memory 0x10001014 32 2]
foreach value $boot_config {
    if {[format "%08x" $value] ne "ffffffff"} {
        resume
        error "Existing bootloader configuration requires review"
    }
}
if {[info exists expected_app]} {
    set current_app [format "%08x %08x" {*}[read_memory 0x0001b000 32 2]]
    if {$current_app ne $expected_app} {
        resume
        error "Installed application does not match the original S130 hub image"
    }
}
echo "Backed-up H0 board confirmed. Programming only the address ranges in the coordinator image."
flash write_image erase $firmware 0 ihex
verify_image $firmware 0 ihex
reset run
shutdown
