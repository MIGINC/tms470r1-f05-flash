# SPDX-License-Identifier: GPL-2.0-or-later
#
# Bench B4: interrupt an erase and see what it leaves behind.
#
#   openocd -f <adapter> -f <target> -c init \
#     -c "source tests/bench/interrupt_erase.tcl" \
#     -c "b4_interrupt <bank> <local sector> <ms>" -c shutdown
#
# then, in a new session, `b4_check <bank> <local sector> <backup> [<sector>...]`.
#
# A reset during an erase can leave depleted bits, which can make other
# sectors of the same bank read wrongly (SPNU213B §3.3.7). Use a sector
# you can afford, with a full backup of the die. Each run is one erase in
# the erase log.

proc b4_interrupt {bank sector ms} {
	if {[lsearch [info procs] halt_both] >= 0} { halt_both } else { halt }
	flash probe $bank
	echo [tms470r1f05 erase_interrupt $bank $sector $ms]
}

# Validate the listed local sectors of the bank, then PSA the whole die in
# modes 0, 1, 2 against the backup's host PSA. Returns 1 if all clean.
proc b4_check {bank backup sectors} {
	if {[lsearch [info procs] halt_both] >= 0} { halt_both } else { halt }
	flash probe $bank
	set ok 1
	foreach s $sectors {
		if {[catch {tms470r1f05 validate $bank $s} o]} { set ok 0 }
		echo "VALIDATE bank $bank sector $s: $o"
	}
	set host [tms470r1f05 psa_file $backup]
	echo "HOST $host"
	foreach m {0 1 2} {
		if {[catch {tms470r1f05 psa $bank 0 $m} chip]} { set chip "ERR $chip" }
		set same [expr {$chip eq $host}]
		if {!$same} { set ok 0 }
		echo "PSA m$m [expr {$same ? {MATCH} : {DIFF}}] $chip"
	}
	return $ok
}
