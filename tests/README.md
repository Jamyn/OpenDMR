# Tests

Every test here runs in CI: a test that cannot run on the CI runners does not belong in `tests/`.

`python3 -m pytest` from the repository root (Windows: `py -3 -m pytest`) runs every test here. From another folder,
name this one (`python3 -m pytest ../../tests`): there, pytest alone finds no tests. Setup: README, "Testing".
These tests need no radio, serial port, SDR, person or firmware cross compiler: a gcc for the PC, Python with pytest
and numpy, and the `p25` and `vocoder` submodules. CI runs `python -m pytest tests` on Ubuntu and Windows (macOS is
off for now) with `OPENDMR_REQUIRE=all`, so a missing prerequisite fails there instead of skipping.

## Where a test lives

One folder per area of the radio a user would name. A new folder is added when its first test is.

| Folder | What it covers |
|---|---|
| `codeplug/` | what the firmware reads from and keeps in the codeplug flash: custom data (key settings and NXDN ID), blank and full channel banks, zone append, DTMF timing, CTCSS and DCS picker, the bands |
| `settings/` | the radio's own settings: kept over a power cycle, flash timeout and retry, unchanged saves, the flash driver with a chip still busy (known faults: the next save after an erase timeout written onto old data, the chip not identified while an erase from before a reset runs), extra options migration and preservation during CPS writes (the P25 voice channel hang's octet, once the spare: an old block's read as 0.4 s, #498), the power-on and lock PINs |
| `calibration/` | startup selection of factory, backup and default tables, including a flash timeout; the FM transmit deviation (#403: between the TX points, kept to them, the 200 MHz split, none from the default table; #445: erased bytes at TX points 2 and 4 are not a deviation of 255); the frequency correction (`freq_cal.c`): its block loaded (erased, in and past +-20 ppm, another magic), set (stored whole, in use at once, refused out of range or on a failed write), kept over a CPS write of the settings' sector beside the options block, and the other station's carrier found in a recording (a plain one and one with a CTCSS tone, within 1 Hz; past the passband's room, on its side and at least half way; the noise alone and a weak one refused) |
| `battery/` | the battery percentage against a faked ADC: while running the same within 1 % as after a restart, draining and charging; steady on a steady battery; the low battery warning at 6.7 V; unmoved by a transmission (known faults: the average of a draining battery stops up to 0.1 V high, the percentage goes up and down, the warning late, #588) |
| `debug_log/` | the debug log on the production flash driver over the SPI flash simulator: its formatter against the C library's `vsnprintf()` (20 000 seeded specs), the ring of sectors (text going on after a power off, the oldest given up, a capture's sector, stock data, a power cut, a full queue), and what the owner's reader `tools/debug/debug_log.py` prints from it |
| `display/` | what the screen shows from the receiver: the S meter scale, bars, and full, compact and thin drawing output; the backlight in each mode (keys, signals, transmissions, the timeout; the input task's passes, uneven and not 10 ms on average) and the night brightness and auto theme by the sun at the GPS or own position (published sunrise and sunset times, and probes between the standard and geometric ones), else the time zone's 7 to 19 hours |
| `audio/` | the radio's sounds: the prompt FIFO's writer mixing a receiver's voice and the beeps, the path and the amplifiers switched in their order and their times (#107), every block played without a gap, a task held up by another; known fault: the amplifier off with the last blocks still in the FIFO; the beeps and melodies measured as played against OpenDM32's tables and the SMS one written out (frequency, length, level, DTMF tones within Q.23's 1.8 %, the other row and column tones 20 dB under), the prompt modes, the boot melody, the TOT warning tone (#470), the low battery beep every 2 minutes; the DMR call audio's buffers, playback, receive AGC and mic capture; the receive AGC on the software receivers' voice (#448); known fault: a buffer decoded into the full ring written over the next one due |
| `behavior/` | position, clock, VOX, YSF keypad gesture, caller history, and caller and codeplug text with host fakes |
| `dual_watch/` | the dual watch: scheduling, hold on a signal, PTT path, on/off, keys and panels; back after a scan started from it (#198); P25 paths (#290): their dwell, a grant followed as the signal, NAC and 16-bit talk group, the monitored path (#290); a path's own zone (#479), the name redrawn (#478); the auto lock given to the home screen (#461); the radio told while the watch stays on a path (a signal, the hang), for the APRS receiver (#541) |
| `scan/` | scan dwell, Hold / Pause / Stop, DMR sync, keypad lockouts, and saved VFO lockouts across restarts |
| `lockouts/` | scan lockouts from the editing screen's Lockout tile and the lockout list, saved VFO lockouts across a restart; P25 talk groups locked out of trunk following (the lists, a write that fails, * on a call followed, the rows, what a restart loads); P25 talk group hold (the held group followed, #402) |
| `radio/` | the radio task's state machine; transmit eligibility (an NXDN96 channel receive only, #510), refusal reasons and configured band limits; the APRS beacon: what is refused, its own frequency tuned and the channel back, the AFSK tones and timing; SSB TX on / off eligibility (#481); known fault: USB / LSB pass the check with SSB TX off |
| `radio_rx/` | the radio task's receive side and API: squelch, CTCSS/DCS, the monitor (#313), channel set up per mode, a digital channel's signal from its noise floor (#404: the settle after a tune, down at once, up 1 dB a second, never under a call, kept over a pause, taken again on another frequency), beeps, scanning, PTT, beacon and data through the task; the FM squelch curve and its 2-reading open and close (#480), one reading opening it while scanning (#517); NXDN96's receiver at 4800 symbols/s on the 25 kHz IF bandwidth, set up again on a rate change (#510), the APRS receiver's audio path (#394: the switch low all the time it runs, whatever the noise does, the FD6818's audio out on under a closed squelch, #393; the switch moved only with the speaker's amplifier off; the broadcast receiver keeping it high, also when the APRS receiver starts under it; the denoise option restarting it; stopped in a scan but run while the dual watch stays on a path, #541), `radio_retune()` (the same channel tuned again for a new frequency correction), USB / LSB received through the CPU (#481), a silent DMR channel's S meter after a change (#447); known faults: one settled reading under the level after a change opens the squelch (squelch_settle_reads), a channel tuned to with a DMR call already on it read free for the whole call |
| `trx/` | the FD68xx transceiver drivers (`trx.c`, `trx_fd68xx.c`, both chips) over a register file: the AFC (0x73) after each mode switch (#491: off in FM, AM, USB / LSB and the CPU's SSB, on at 550 Hz in the digital modes, FM after DMR, the CPU's SSB after DMR); the IF bandwidth (0x43) in each mode, narrow and wide: the digital modes' 25 kHz when wide, for NXDN96 (#510); the frequency correction (`trx_set_correction()`) on every word, receive, tune, transmit and both DMR bursts, rounded to the 10 Hz step |
| `input/` | the keys as the input task reads them (`input.c`): press, long press, repeats, release, the side buttons as modifiers; a release the UI's full queue refused posted again before the key's next press (known faults: lost, the PTT's kept the radio transmitting) |
| `tx_core/` | the transmit side and VOX through the radio task (known fault: a VOX release the UI's full queue refused never posted again); SSB transmit start and stop in order (#481), the PTT with the APRS receiver running: the speaker's amplifier off 20 ms before it stops (#394), the cable's SSB test, the DMR table after SSB (#484), YSF's GPS in a transmission (#483); known faults: the VOX keys on USB / LSB with SSB TX off, the SSB test starts during a DMR transmission; codeplug writes confined to their record; DMR layer 2 error limits and layout; the MDC1200 packet decoded back |
| `messaging/` | text messages kept in flash (reload, full box, delete, send, acknowledgement), DMR text messages against captured radios, DMR ID database lookups in every format, and LRRP positions from other radios (#397: upstream's `dmr_soft/c/lrrp_test.c`, and every cut and octet value of its documents and their datagram, read within their buffers) |
| `dmr/` | DMR: a channel's own DMR ID when transmitting; the Voice LC header and terminator as whole bursts (`make_lc_vectors.py` makes their vectors) |
| `dmr_call/` | DMR call layer: channel set-up, RX group and call filters, last heard, talker alias, GPS, LRRP positions to Last heard (#397: the filters, a sender updated in place or added once, the panel of the call shown), receive beeps, interrupt routing |
| `dmrsoft/` | DMR in software: 4FSK demodulation from an independent signal generator, calls and data received and transmitted (an LRRP report's position to Last heard, not to the text messages), direct and repeater timing |
| `cable/` | the programming cable's requests: each answered whole as before, and one cut short refused, not run on an earlier request's bytes (#323); one too long refused at once (#125); what each may read and write (the window, the language and font area raw, the debug area read only, the calibration never written, nothing while locked); the speed kept or dropped, the restart and the update run by the link task itself; the command line (`D t`, docs/cli.md): each command's words, numbers and limits, its whole reply and what it did (UI events, the VFO or channel set in the UI task's turn and never later, APRS, text messages, memory, the chips' registers, flash); numbers read as the radio's 32-bit `long` reads them on every host (`cli_long32.h`); known faults: a leading 0 read as octal, an unsigned number past 32 bits saturated (`mem set ADDR 4 4294967296`), a long NAC word cut, a text over 199 octets cut, `fd read 0 256` cut without an error, `aprs gateway 16777215` read back as the default; the `ssb` commands (#481), `set rate=48|96` and `on_mode ... rate=` for NXDN96 (#510), `state ui` on the editing screen and its value page (#521) and the frequency correction's (`freq_cal`), `state ysf`, the aprs beacon frame FLAGS |
| `hotspot/` | the MMDVM hotspot over the cable: replies and NAKs, band checks, CW ID, network calls to the transmitter, received calls to the host, timeout |
| `m17/` | M17: packet text messages; the stream receiver on damaged input (late entry, damaged LSF, cut-off calls, noise, false syncs, erasures), each case followed by a good call |
| `nxdn/` | NXDN: transmit against an independent model and TS 1-A, a call sent and received again (also at NXDN96's 4800 symbols/s through TS 1-A's transmit filter, and not found by a receiver at the other rate, #510), recovery after damaged headers, SACCH and FACCH1 coding, the FSW, LICH and PN9 scrambler, a call begun on two frames in step and never on noise |
| `dstar/` | D-STAR against a model of the standard written here: the header's P_FCS (X.25 check value), coding, interleave and scrambler (the 802.11 PN), whole calls through the receiver (bit errors, a header lost, a late start, data syncs missed, the end), the transmitted slow data, and GMSK through the demodulator (clock offsets, sample phases, polarity) |
| `codec2/` | Codec 2 3200 (M17's voice) against the reference, libcodec2: the encoder's frames field by field (speech, a fricative, near silence, DC, a tone, noise, its first frames), the decoder's samples as waveform and level against the reference with its bass boost on, and as shipped (bass boost off) pinned to the firmware's own samples (from its first frame, random frames as bit errors leave them); `make_codec2_cases.py` makes the vectors with libcodec2 |
| `ysf/` | YSF header and callsign data vector, FICH single-bit correction, receiver reacquisition, and the room command's DTMF frames read by YSFGateway |
| `radio_glue/` | the NXDN, M17, YSF, D-STAR and P25 receivers' glue (`*_radio.c`) with the task (`afrx.c`), vocoder, playback and transmit FIFO faked: calls made with each core's transmitter and sent through a channel model into its demodulator (the call shown and ended, last heard, every voice frame decoded in order); what each transmits read back with the core's receiver (callsigns, frame numbers, voice in order, the end); M17 texts, YSF room commands, P25 trunk following (grants by the DMR filter, lockouts, encryption; the voice channel hang, #498: a reply there played as its own call, back after the hang or at a lockout, none at the default 0.4 s); calls fed in parts (#485), the YSF GPS position codec, received and sent (#483); the receivers' task itself (`afrx.c`): every half in order, halves missed counted (also two missed, the half selector back where it was; known fault: counted one short when the late half is read sooner after its end), the PTT's and data's transmissions, the samples' clock, the transmit FIFO |
| `editors/` | the editor screens on the real UI stack and codeplug: channel details (no OK / Cancel: written when left or at the power off; the NXDN Rate row, NXDN96 receive only, #510; a VFO's contact or TG list changed forgetting what was picked on it, its timeslot changed set as * sets it, #516), the channel grid of a hold of the menu key (#521: the RX card's knob by the channel step with TX following, the TX card's through the repeater shifts, frequencies typed on the cards; the tiles of use in the mode, those a channel and a VFO share in the same places; each change at once, written when the grid is left or at the power off; the value page's OK / Undo; the actions, Write ch and New chan asking first; `channel_grid_describe()`; known faults until their pull requests are merged: the TX knob after a typed frequency (#553), a lockout lost on leaving after another change (#554), VFO A still edited after the grid picks B (#555)), number entry (TG / PC / own ID / DTMF) and contacts; what each save writes to the flash. The settings screens too: the Options lists (each value within settings.c's power-on ranges, a change in use at once and saved when the list is left, every row numbered, digits jumping to a row, two within 0.5 s one number; the APRS smart beaconing values at 0 shown as their minimum and past their maximum as it, LEFT / RIGHT within the ranges (#497); the SSB TX row, Rx AGC row, Timeout beep switch, Send via YSF / All; P25 hang's steps 0.4 to 10 s, #498), the quick keys' menu numbers (25 is APRS options again, #546), the APRS denoise row, the PIN and lock screens, key settings and last heard. The text messages' screens over a store in RAM: the boxes, reading, Send again and Reply in the message's own mode only (#244), deleting with SK2 (#164), writing, the quick texts, the new message notice, a message not sent where the PTT may not transmit (the notice says Rx Only, out of band or RF no lock). The caller panel of each mode: a DMR caller by the talker alias of any last heard entry (#33), an unknown one's number once (#38). The transmit screen (its own program, `tx_screen`): keyed on its first timer, the refusals, the PTT latch only with a channel timeout and never the VOX's (#62), the timeout and its warning beeps, the DMR start beep, no repeater, 1750 Hz and DTMF keys, a DTMF sequence. The satellite screen (`satellite_screen`) over the real predictions (the elevation filter and signal view, #438; the filter on from the start when its threshold is over 0, #508): the passes in time order, kept from one visit to the next and the track worked out once a pass (#104), the Doppler corrected channel, an APRS beacon through the satellite (#55); known fault: the last visit's list shown over passes predicted again until their maxima are known. The FM radio (`fm_radio`) with its event hook: keys and digits, the squelch, what is kept, the channel first (#135): a call takes it home paused, back once quiet, off after a key or another screen. The GPS screen (`gps_screen`): the Maidenhead locator against published squares, degrees or degrees, minutes, seconds, the fix, the sky plot, the GPS on / off, the status bar's second item beside the time, GPS pin, 100 % and padlock ("No fix", the satellite mode, a colour code, #514). The radio info (`radio_info`): the list, the time, date and location typed and set (the location's fields chosen with UP / DOWN, # their hemisphere, #380), what is refused; the location typed saved (#355); known faults: 31 February, 90.5 N and 180.5 E taken. The UI task's own loop (`ui_loop`): keys drawn at once and other changes every 50 ms, data events merged, the timer and the queue in turns under a stream of events, notices (their time rounded up to 100 ms), key beeps, screenshots. The CPS, hotspot, RSSI and boot screens and the zone list's menus (`screens`), drawn only when they ask: the CPS screen over any other with the first codeplug data, the part by its address and how far, Reading / Writing, keys doing nothing, back to what it covered after the close; the hotspot screen started when a host talks MMDVM, waiting, the host's address, calls in and out with their frequency and power, the back key with BlueDV, the radio left to the hotspot while it runs, gone when the hotspot ends; the RSSI screen's dBm, S meter, frequency and mode, read every 200 ms and drawn again only on a change, * for the raw readings, back; the boot screen only with its option and a stored image, every pixel of the image on the LCD, a moment or a key, then the theme; main menu -> Zone and the grid's Add zone tile (the zone made current and saved, the channel appended); known faults: talkaround one flag for every channel, Undo on the Lockout tile not putting it back, the Tone tiles shown outside FM, a deleted contact shown empty, the DMR ID database's addresses off by the CPS's 0x20000, a hotspot screen or the CPS screen left for good after a CPS read while the hotspot runs or ends, no power shown at MMDVMHost's 100 %, FM shown for an M17 channel |
| `p25/` | the HR_C7000 physical layer (`p25_phy.c`) over a model of the modem from `docs/p25.md` and `nxdn/README.md`: the receive set up and its blocks, the capture, the transmit FIFO and the send RAM's halves read on the modem's own timer (the test call decoded with the p25 submodule's receiver, streams, underruns, a start at a given time), the FM recording read back sample for sample (early quarters, late readers); as released and with `DEBUG=modem`; the FM recording read in parts as it is written (#485: every sample in order, none sooner than 2 ms after it was written, a late reader); known fault: the parts reader gives up a half at 30 ms, before its 32 ms end, and counts itself late; the p25 submodule's IMBE decoder on speech with bit errors (`imbe_errtest.c`: 3 % and 5 % independent errors and bursts, frames repeated and muted, the distance from the error-free decode; known fault until va3bpf/p25-core has TIA-102.BABA's error handling: every error case) |
| `home_screens/` | the channel and VFO screens: keys, zones and their last channel, frequency typing and steps, scan (its card, UP / DOWN pausing and going on, the knob, Stop mode's card, #382; the VFO scan's range in MHz without its zeros, clear of the title, #528) and tone scan, calls, the monitor keys, * on a P25 call followed, what is drawn; the menu key on both screens (#521: a click opens the main menu, a hold the channel grid, SK2 + click the details); the zone list over them (main menu: the zone picked on the channel it was left on, saved, no TG override left; the grid's Add zone: the channel at the zone's end, kept, not twice); talkaround through `channel_actions_talkaround()` (TX on the repeater's output, direct, reverse over it); NXDN96 vs NXDN48 (12.5K / 6.25K, NXDN96 Rx Only, no TX frequency on a channel, #510); a Stop mode scan stopped on a call moving on with UP / DOWN or the knob (#444); the channel's TX contact (#476), P25 talk group hold (#402), the P25 NAC as the radio gives it (the one heard on any NAC, #454), the auto lock through `lock_screen_auto_lock()` (#442), the top bar's battery percentage beside the time (#487), the squelch range; known fault: a USB / LSB channel shows its power, not Rx Only, with SSB TX off |
| `fm/` | the FM broadcast receiver over a model of the RDA5807M's registers: power up in the datasheet's order (the crystal's 0.5 s, the amplifier before the sound), tuning and seeking, the pause for the channel (#135), RDS name and radio text as IEC 62106 sends them (a name never mixed from two, a group read twice taken once) |
| `language/` | the interface language over slots built by the CPS's own `tools/text/langfile.py`: which slots count (CRC, length, each code once, English built in), English for a string missing, unknown, unterminated or with other format specifiers, a slot filled to its end, the choice in "DT" 8 and the older "DT" 4 and bit 19, choosing one, reading the slots again after the CPS wrote; the font files (`font_cjk.c`) built with `tools/fonts/mkfont_pack.py`'s own code: the size for each built-in font, every level drawn, the caches, the current language's file first, GB2312 names against Python's codec, damaged directories and files refused, erased glyph data drawn inside its box |
| `position/` | APRS beacons and frames (position format, smart beaconing, manual beacons, Send via YSF / All), APRS received (#381: `tools/aprs`' parser cases and AFSK demodulator in noise, the parser under fault injection; a position past a pole or the date line, or with 60 minutes or more, refused, #446), smart beaconing values outside the options' ranges used within them (#497: all 0 beacons at once, then 60 s on; each field at 0 and past its maximum), GPS NMEA parsing and clock, satellite pass prediction, the automatic timezone from the embedded database against IANA tzdb (`make_timezone_cases.py` makes the expected offsets: rerun it when `src/services/timezone-data/tzdb.bin` is rebuilt) |
| `modules/` | a submodule's own tests (`p25`) |
| `tools/` | PC tools that ship with the firmware (the release tool) |
| `selftest/` | the runner itself (compiler discovery, skips, `OPENDMR_REQUIRE`, undeclared markers) |
| `lib/testlib/` | the helpers: `need()` for a prerequisite, `cc.py` to find gcc and build a C program, `required_modules.py` for the modules CI must run, the coverage summary |
| `lib/c/` | C shared by several tests: `flashsim.c`, the SPI flash under the firmware's own `flash.c`; `m17_spec.h`, the M17 specification's CRC and addresses; `radio_task_fakes.h`, the radio task tests' checks, call log and fake clock and task; `scenario.c`, a program's scenarios run one a run with their `FAIL` and `END` lines |

## Adding a regression test

1. Write a C program next to its wrapper (`tests/<area>/<name>_test.c`). Link the firmware's own `.c` files and stub
   only what is below them: the flash, the RTOS calls. `tests/codeplug/dtmf_timing_test.c` is a small example.
   It prints `FAIL <case>: <what> is <got>, expected <want>` and exits 1, or exits 0.
2. Give the cases that come from a reported bug a comment naming the issue (`va3bpf/OpenDMR#177`), what broke,
   and where the expected value comes from: the issue, the maintainer, a spec or the manual. Do not copy it from the
   code under test.
3. Add `tests/<area>/test_<name>.py` with a `CProgram` (sources and includes from the root) and `check_c`, and add
   its path to `REQUIRED` in `tests/lib/testlib/required_modules.py` with what it protects. A new prerequisite (a Python
   module, a submodule) goes in `HINTS` in `tests/lib/testlib/__init__.py` and is installed in
   `.github/workflows/host-tests.yml`, or the test skips on a PC and fails in CI.
4. Check that it fails without the fix. Build it against the file as it was before the fix (`git show <fix>^1:<path>`)
   and see the `FAIL` lines name the bug.

After an upstream merge, a program that no longer links fails every one of its tests with one line:
`<program> did not link, nothing defines: <names>`. The code under test calls something new. Add a fake for each
name, recording what a test may check, or list the `.c` that defines it in the `CProgram`. A strict xfail whose
program did not build counts as failed, not as the expected failure, because its bug was not run. A list the test
mirrors from the firmware, such as the channel details' row enum, says so in a comment and checks itself against the
screen (`cd_row_order`).

## Settings power-cut diagnostic

The regular suite checks save retry after an erase timeout and zero erases or page writes for identical settings.
To run the diagnostic sweep on Linux, build the same test executable with pytest, then run its `sweep` case:

    out=$(mktemp -d)
    python3 -m pytest tests/settings/test_save_flash.py --basetemp="$out/pt"
    "$out/pt/c0/settings_save_flash" sweep

The sweep stops after each possible number of completed flash operations and reloads settings as at boot. On the
current driver, a cut after erase and before the first page restores defaults. Once the first page is written,
the updated options survive, while the fixture's neighboring bytes stay erased until the last page is written.
The simulator models cuts between operations. The diagnostic reports intermediate outcomes without requiring data loss.

## Coverage

CI's Ubuntu leg reports to Codecov which firmware lines the C tests run. To see it locally (`pip install gcovr`):

    OPENDMR_COVERAGE=1 python3 -m pytest --basetemp=/tmp/pt
    g="gcovr --root . --exclude tests/ --exclude tools/ --exclude .*_test\.c$ --exclude .*/test/"
    $g --json-summary /tmp/first.json /tmp/pt
    python3 tests/lib/testlib/coverage_baseline.py /tmp/first.json /tmp/pt
    $g --json-summary /tmp/cov.json /tmp/pt && python3 tests/lib/testlib/coverage_summary.py /tmp/cov.json

`coverage_baseline.py` compiles the in-scope firmware files no test builds, so they count at 0% instead of
dropping out of the total. The goals, reported at the top of `summary.md` and the CI job summary:
(a) 70% of the lines in scope, (b) 80% of the lines in the high-value files (stored data, transmit, DMR,
receive/scan/dual watch, text messages). `OUT_OF_SCOPE` and `HIGH_VALUE` in `coverage_summary.py` define both.
The Ubuntu job uploads the `host-coverage` artifact: `index.html` per file, `summary.md` for the goals, a
50%-per-file tracker and the files below it, most uncovered lines first.

## Hardware

Nothing here needs hardware or a person, and nothing may: such a test cannot run in CI. Those tests live in `bench/`,
which a plain `python -m pytest` never collects. They run only when you name this folder and their devices:

    python3 -m pytest bench --radio /dev/ttyUSB0                  # Windows: py -3 -m pytest bench --radio COM6
    python3 -m pytest bench --radio COM6 --radio2 COM7 --sdr 00001234 --manual

| Marker | Needs | Fixture |
|---|---|---|
| `radio` | `--radio PORT`: one radio on its programming cable | `radio` (`tools/debug/radio.py`), or `radio_port` |
| `two_radios` | `--radio PORT --radio2 PORT`: two radios, each on its own cable | `radio` and `radio2`, or their ports |
| `sdr` | `--sdr SERIAL`: a receive-only RTL-SDR | `sdr_device` |
| `manual` | `--manual`: a person sets the radio up, presses keys, watches or listens | `ask(question)`: True for y; skips without a terminal |

A test with several markers needs all of them; one whose devices are not named is skipped, saying what to give
(`-rs` lists them). A bench test without a device marker is refused, and so is a fixture used without its marker.
Each radio is opened once a session and is at the home screen before each test. Before its first test its stored
data is read (`tools/debug/snapshot.py`, about 30 s) and kept beside pytest's temporary folder as `bench-radio.json`
and `.bin`; after the last test it is read again and the session fails if anything changed, so a test that writes
must put back what it wrote. An empty comparison shows that nothing was written to flash: a setting changed and not
yet saved (the radio saves when a menu closes or at power off) does not show. A session that stops leaves the files,
and the next run refuses to start until the radio has been checked against them and they are deleted.

A test that keys a transmitter says so, and keys only through `ptt`:

    @pytest.mark.two_radios
    @pytest.mark.transmits(144_100_000, power='low', load='dummy', licence='amateur', seconds=120)
    def test_scan_stops_on_a_signal(radio, radio2, ptt):
        with ptt(radio2):
            ...

It runs only when the bench states the same conditions (`--rf-load dummy --licence amateur`), and the run's header
lists each transmission. `ptt` refuses a radio set to another frequency, releases the key however the block ends, and
fails the test if the key was held longer than `seconds`. The power is recorded, not checked.

`tests/selftest/test_devices.py` checks the gate, and that nothing in `tests/` uses a device marker, fixture or library.
The gate is `tests/lib/testlib/devices.py`. `bench/codeplug/` holds the zone tests: `tools/debug/codeplug_zone.py`
swaps a test zone in for the radio's own zones and channels and puts them back (an English radio, Dual Watch off,
no power-on PIN). `bench/scan/` holds the scan lockout test: two radios, the second transmitting on 144.100 MHz
into a dummy load.
