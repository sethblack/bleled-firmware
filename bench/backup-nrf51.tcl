proc read_block {file address size} {
    for {set attempt 0} {$attempt < 12} {incr attempt} {
        if {![catch {dump_image $file $address $size} result]} {
            return
        }
        sleep 20
    }
    error [format "Could not read the block at 0x%08x: %s" $address $result]
}

init
if {[info exists expected_ficr]} {
    set words [read_memory 0x1000005c 32 3]
    set actual [format "%08x %08x %08x" {*}$words]
    if {$actual ne $expected_ficr} { error "Connected chip does not match the identified target" }
}
halt 1500
wait_halt 1500
flash probe 0
set result [catch {
    for {set pass 1} {$pass <= 2} {incr pass} {
        for {set addr 0} {$addr < 0x40000} {incr addr 0x400} {
            set file [format "%s/flash-%d-%05x.bin" $backup_dir $pass $addr]
            read_block $file $addr 0x400
            if {($addr & 0x3fff) == 0} {
                echo [format "Backup pass %d: reached 0x%05x" $pass $addr]
            }
        }
        read_block "$backup_dir/uicr-$pass.bin" 0x10001000 0x400
    }
} message]
resume
if {$result} { error $message }
shutdown
