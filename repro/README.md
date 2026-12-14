# Radio reproduction scripts

Scripts that reproduce a fault on a DM-32UV over the cable, one folder per upstream pull request. They moved here from the
old `repro/*` branches of this fork. Run each from the root of a checkout (they import `tools/debug/radio.py` and
`tools/debug/dm32dbg.py` by that relative path), e.g. `python3 repro/c01/repro_c01_burst_time.py --help`. Most need the
ELF of the build on the radio (`src/build/opendmr.elf`).

| Folder | Reproduces | Upstream |
|---|---|---|
| `c01` | DMR repeater mode: after 9.3 hours of receive, a transmission starts 13 minutes late | va3bpf/OpenDMR#427 |
| `c02` | Power off can cut a flash write and lose the settings, the PIN and the options | #428 |
| `c03` | Turning the radio off during Power To All can lose the last channel and settings | #433 |
| `c04` | A stalled radio answers every cable request from the timer interrupt | #431 |
| `c07` | Hotspot: network DMR frames write past two arrays | #424 |
| `c08` | The clock jumps back after 49.7 days; squelch and VOX tick wraps | #430 |
| `c10` | GPIO: a pin write undoes a PA, LNA or LED switch made at the same moment | #421 |
| `c12` | Cable: a command line cut short or garbled runs on an earlier request's bytes | #422 |
| `c16` | Dual watch: an NXDN, M17, YSF or D-STAR path transmits to the selected path's target | #435 |
| `c17` | M17, YSF, D-STAR and APRS transmit with no callsign when none is set (screenshot of the refusal) | #436 |
| `c18` | Power off in a settings menu with an unconfirmed change rewrites the settings sector twice | #426 |
| `c19` | Flash: cost of the wait-before-command change on a healthy chip | #420 |
| `c22` | M17 text messages: the same text from a second station is dropped as a repeat; DMR slot watch | #423 |
| `c25` | A PTT release the full UI queue refuses is lost, and the radio keeps transmitting | #410 |
| `c26` | PTT lock: DTMF, the satellite pass view and the YSF room command still transmit | #429 |
| `c27` | A settings list sent home from under another screen keeps its change not confirmed | #432 |
| `c28` | Number entry: the knob rewrites an All Call or DTMF code; Last Heard picks a different caller; talkaround (screenshots) | #425, #434 |
| `c29` | Auto Power Off doesn't switch the radio off: it restarts about 10 s later | #417 |
| `reset-count` | `state reset`: watchdog_resets reads 4294967295 after a firmware update | #437 |

`reset-count/repro_reset_count.py` finds `tools/debug` from its own location (the checkout root, two folders up).
