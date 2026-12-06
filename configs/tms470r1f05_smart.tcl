# SPDX-License-Identifier: GPL-2.0-or-later
#
# PSA smart-diff helpers for the tms470r1f05 driver: compare the chip's
# per-sector signatures against an image's, and reflash only the sectors
# that differ. Every reflashed sector is logged, so a sector that never
# converges stays visible.
#
# Source after a target config from configs/target/.

# Sector geometry in device offsets, {global_index offset size}. This is
# the TMS470R1VF67A (SPNS004I Table 3); set ::FS_SECTORS before sourcing
# for another part, from src/tms470r1f05_layout.c.
if {![info exists ::FS_SECTORS]} {
    set ::FS_SECTORS {
        { 0 0x00000 0x04000}  { 1 0x04000 0x04000}
        { 2 0x08000 0x08000}  { 3 0x10000 0x08000}
        { 4 0x18000 0x08000}  { 5 0x20000 0x08000}
        { 6 0x28000 0x08000}  { 7 0x30000 0x08000}
        { 8 0x38000 0x04000}  { 9 0x3C000 0x04000}
        {10 0x40000 0x10000}  {11 0x50000 0x10000}
        {12 0x60000 0x10000}  {13 0x70000 0x10000}
    }
}

# Bank base, taken from `flash list` rather than assumed.
proc fs_bank_base {bank} {
    foreach b [flash list] {
        if {[dict get $b name] eq $bank} { return [dict get $b base] }
    }
    # Numeric bank id: `flash list` is in declaration order.
    set l [flash list]
    if {[string is integer -strict $bank] && $bank < [llength $l]} {
        return [dict get [lindex $l $bank] base]
    }
    error "fs_bank_base: no such flash bank: $bank"
}

# Size of a bank, taken from `flash list`.
proc fs_bank_size {bank} {
    foreach b [flash list] {
        if {[dict get $b name] eq $bank} { return [dict get $b size] }
    }
    set l [flash list]
    if {[string is integer -strict $bank] && $bank < [llength $l]} {
        return [dict get [lindex $l $bank] size]
    }
    error "fs_bank_size: no such flash bank: $bank"
}

# The global sector indices this bank owns, in bank order.
proc fs_bank_globals {bank} {
    set base [fs_bank_base $bank]
    set size [fs_bank_size $bank]
    set out {}
    foreach s $::FS_SECTORS {
        lassign $s g off len
        if {$off >= $base && $off < $base + $size} { lappend out $g }
    }
    return $out
}

proc fs_sector_offset {g} { return [lindex [lindex $::FS_SECTORS $g] 1] }
proc fs_sector_size   {g} { return [lindex [lindex $::FS_SECTORS $g] 2] }

# Whole-bank read to a file. The caller supplies the name so the bench
# log and the file agree.
proc fs_backup {bank outfile} {
    echo "fs_backup: bank $bank -> $outfile"
    flash read_bank $bank $outfile
    echo "fs_backup: done"
    return $outfile
}

# Compare the chip's per-sector signatures against the host's map of
# $file. Prints a per-sector table and returns the number that differ.
# Both maps cover the whole die, whichever bank is named.
proc fs_psa_validate {bank file} {
    set host [tms470r1f05 psa_file $file]
    set chip [tms470r1f05 psa $bank]

    set n [llength $::FS_SECTORS]
    if {[llength $host] != $n || [llength $chip] != $n} {
        error "fs_psa_validate: expected $n signatures each, got\
               [llength $host] host / [llength $chip] chip"
    }

    set ndiff 0
    echo "sector       host         chip"
    for {set i 0} {$i < $n} {incr i} {
        set h [lindex $host $i]
        set c [lindex $chip $i]
        if {$h eq $c} {
            set mark "match"
        } else {
            set mark "DIFF"
            incr ndiff
        }
        echo [format "  %2d   %s   %s   %s" $i $h $c $mark]
    }
    echo "fs_psa_validate: $ndiff of $n sectors differ"
    return $ndiff
}

# Copy [offset, offset+len) out of $src into a fresh file, so
# `flash write_bank` can be pointed at exactly one sector's worth.
proc fs_slice {src offset len outfile} {
    set in [open $src rb]
    seek $in $offset
    set data [read $in $len]
    close $in
    if {[string length $data] != $len} {
        error "fs_slice: $src is short — wanted $len bytes at $offset,\
               got [string length $data]"
    }
    set out [open $outfile wb]
    puts -nonewline $out $data
    close $out
    return $outfile
}

# Reflash only the sectors whose signature differs.
#
# $file is a whole-device image: sector slices are cut from it by device
# offset. Key rows are handled by the driver's key policy (clamped unless
# `tms470r1f05 keys_allow` was given).
proc fs_smart_program {bank file} {
    set ndiff [fs_psa_validate $bank $file]
    if {$ndiff == 0} {
        echo "fs_smart_program: bank $bank already matches $file — nothing to do"
        return 0
    }

    set stamp [clock format [clock seconds] -format %Y%m%d-%H%M%S]
    fs_backup $bank "fs_backup_bank${bank}_${stamp}.bin"

    set host [tms470r1f05 psa_file $file]
    set chip [tms470r1f05 psa $bank]
    set base [fs_bank_base $bank]

    set done {}
    foreach g [fs_bank_globals $bank] {
        if {[lindex $host $g] eq [lindex $chip $g]} { continue }

        set dev_off [fs_sector_offset $g]
        set len     [fs_sector_size $g]
        set bank_off [expr {$dev_off - $base}]
        set idx [lsearch -exact [fs_bank_globals $bank] $g]

        echo [format "fs_smart_program: reflashing global sector %d\
              (bank sector %d, device 0x%05X, %d bytes)" $g $idx $dev_off $len]

        set tmp "fs_slice_g${g}_${stamp}.bin"
        fs_slice $file $dev_off $len $tmp
        flash erase_sector $bank $idx $idx
        flash write_bank $bank $tmp $bank_off
        file delete $tmp
        lappend done $g
    }

    echo "fs_smart_program: reflashed global sectors: $done"
    set left [fs_psa_validate $bank $file]
    echo "fs_smart_program: $left sector(s) still differ after reflash"
    return $left
}
