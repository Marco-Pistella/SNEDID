# SNEDID - SetNvidiaEDID

**Change the display timing Nvidia G80 and newer cards use in DOS** (resolution, refresh rate, blanking), without flashing anything. Current version: V10, beta.

**Discussion, results and beta testing:** [VOGONS thread][vogons]

## What it does

On Nvidia G80 and newer cards (GeForce 8 onwards) the video BIOS reads your monitor's EDID at boot, keeps a copy of it in video memory and derives the native display timing from that copy. So in DOS you normally get the monitor's preferred timing, usually 60 Hz on an LCD, even though many VGA games were made for 70 Hz.

SNEDID edits that copy, so the VBIOS uses your timing at the next mode change, within the [pixel clock limits](#vbios-pixel-clock-limits) below. It can also help when a monitor or adapter reports an unsuitable EDID.

- Nothing is flashed: the change lives in video memory and disappears at reboot.
- The original EDID is saved first and can be restored.
- It can remove the CEA extension from that copy, or add one when it is missing.
- It handles several monitors (by default it changes the one on screen) and checks the new timing against what the monitor says it supports.

## Requirements

- Nvidia G80 or newer as the primary video card.
- Real-mode DOS (not a Windows DOS box), 386 or better.
- SNEDID reads the screen timing up to Blackwell. Turing and Ampere VBIOS images have the same KDASHARE header and I/O window, but SNEDID has not been run on those cards yet, so reports are welcome.

## Files

| File | Description |
|---|---|
| `SNEDID.EXE` | the program |
| `SNEDID.C` | source (Open Watcom: `wcl -bt=dos SNEDID.C`) |
| `SNEDID.TXT` | full documentation |
| `WHATSNEW.TXT` | what changes in each version |
| `PRAMIN.COM` | dumps the 1 MB PRAMIN window, for bug reports |
| `PRAMIN.ASM` | source (`TASM PRAMIN.ASM`, then `TLINK /t PRAMIN.OBJ`) |

## Usage

```
SNEDID show
SNEDID set=[#ID,]X,Y,F[,B][,force]     e.g.  SNEDID set=1920,1080,50
SNEDID raw=[#ID,]<36 hex digits>[,force]
SNEDID cea=[#ID,]off|on
SNEDID reset [#ID]
```

- `show` lists every monitor EDID the VBIOS keeps, its backup, the timing on screen (the "Used" row) and whether it comes from the DTD.
- `set` builds a new timing keeping the blanking times and centering of the monitor's own one (`B` scales the blanking, in percent).
- `raw` writes the 18 bytes of a detailed timing descriptor.
- `cea` removes the CEA extension or adds a minimal one.
- `reset` puts everything back.

Without `#ID`, `set`, `raw` and `cea` work on the monitor that is on screen: the first record whose "Screen" line in `show` names a head (the first EDID record, if none does). `reset` without `#ID` restores all the backups.

`#ID` selects a monitor, as listed by `show`. SNEDID tells which monitor a head is showing from its timing, so with several monitors it cannot always be sure (same timing, or a fallback): `set`, `raw` and `cea` then print a note, and `#ID` settles it.

After any change, switch video mode (for example `MODE CO80`) and check with `SNEDID show`.

## VBIOS pixel clock limits

Each VBIOS has a maximum pixel clock for each connection. A timing above it is discarded, usually in favour of 1280x1024@60. These are the limits I found by reverse engineering (MHz). The code after each card name is the VBIOS entry point, the offset of its INT 10h handler in segment C000h; SNEDID show prints it, so you can tell whether your VBIOS is in the table.

| VBIOS | Connection | With CEA | EDID only |
|---|---|---:|---:|
| 8400GS_1A42 | DVI-I digital, single link | 165.00 | 165.00 |
| 8400GS_1A42 | VGA / DVI-I analog | 165.00 | 165.00 |
| GT210_17CB | HDMI | 225.00 | 165.00 |
| GT210_17CB | DVI-I digital, dual link | 225.00 | 330.00 |
| GT210_17CB | VGA / DVI-I analog | 400.00 | 400.00 |
| GT550_17E9 | HDMI | 225.00 | 165.00 |
| GT550_17E9 | DVI-I digital, dual link | 225.00 | 330.00 |
| GT550_17E9 | VGA / DVI-I analog | 400.00 | 400.00 |
| GT740_1A76 | HDMI | 164.99 | 164.99 |
| GT740_1A76 | DVI-D, dual link | 164.99 | 329.99 |
| GT740_1A76 | VGA | 400.00 | 400.00 |
| GT1030_17DC | HDMI | 164.99 | 164.99 |
| GT1030_17DC | DVI-D, single link | 164.99 | 164.99 |
| GT1050_17EA | HDMI | 164.99 | 164.99 |
| GT1050_17EA | DVI-D, dual link | 164.99 | 329.99 |
| GT1050_17EA | native DisplayPort | see below | see below |
| GT1050_17EA | DP++ with HDMI/DVI adapter | 164.99 | 164.99 |

- **With CEA** means EDID 1.3 or later with a CEA-861 revision 3 extension in KDASHARE. The maximum TMDS clock declared in the HDMI blocks (VSDB, HF-VSDB) does not change the limit.
- DVI dual link: the 330 MHz need a dual-link monitor, because without CEA, from 165 MHz up, the VBIOS turns on the second link.
- DisplayPort at 8 bits per colour: 4 lanes allow 216 MHz at 1.62 Gbps, 360 MHz at 2.7 Gbps and at least 655.35 MHz (the DTD maximum) from 5.4 Gbps up. 2 lanes allow 108, 180, 360 and 540 MHz at 1.62, 2.7, 5.4 and 8.1 Gbps. There is also a check on the minimum horizontal blanking.
- The 8400GS on digital DVI also accepts only refresh rates from 50 to about 80 Hz.
- The GT 740 on HDMI has a CEA bug: it reads offset 00h instead of 80h, so the extension never reaches KDASHARE. GT 210, GT 550, GT 1030 and GT 1050 read it correctly.

So to go beyond 165 MHz on a 1080p monitor, use HDMI on a GT 210 or GT 550 (up to 225 MHz, with CEA) or DisplayPort on a GT 1050. On the HDMI of the GT 740, GT 1030 and GT 1050 the only way is less blanking (the B parameter, or raw).

Since the VBIOS looks at the cached EDID, SNEDID should also be able to move these limits: **cea=on** on the HDMI of a GT 210 or GT 550 whose CEA extension is missing (165 to 225 MHz), **cea=off** on dual-link DVI (up to about 330 MHz on GT 210, GT 550, GT 740 and GT 1050). Change the video mode afterwards; reset restores the original EDID.

## Testing and reporting

1. Boot plain DOS with the Nvidia card as primary and run:
   ```
   SNEDID show > SNEDID.LOG
   ```
   Post SNEDID.LOG in the VOGONS thread with your card model, monitor model, **connector** (VGA / TV / DVI-I / DVI-D / HDMI / DisplayPort) and any adapter in between.
2. Save your monitor's EDID as well: in [X-VESA](https://github.com/Marco-Pistella/X-VESA) press F9 (EDID read) and save it.
3. Change only the refresh rate, keeping the native resolution, for example:
   ```
   SNEDID set=1920,1080,50
   ```
   (about 120 MHz, below every limit; if your monitor doesn't go below 56 Hz, use 56). Keep any other timing below your card's limit: SNEDID shows the clock in the Bandwidth column. Then change video mode (MODE CO80, or start a game), run SNEDID show again and report:
   - the "Screen" line of SNEDID show (the DTD is in use, still the original one, or a fallback) and the "Used" row, which is what is on screen;
   - what the monitor's OSD shows: **works / doesn't work**;
   - the frequencies measured by X-VESA: select a mode, press ENTER, then 4 "Detect scan timings".
4. If the table above applies to your card, also try SNEDID cea=on or cea=off, change the video mode and report what SNEDID show says.
5. Undo with SNEDID reset, or just reboot.

**Safety:**

- If the screen goes black or says "out of range": type SNEDID reset and ENTER blindly, then MODE CO80, or simply reboot.
- If SNEDID answers "Not supported", send me that message instead of adding ,force. Use force only if you know your monitor can take that timing, and **never on a CRT**.

**If it doesn't work** (the refresh doesn't change although the clock is below the limit, KDASHARE is not found, anything odd), I need a memory dump:

1. Run SNEDID show and note the **I/O Base** value in the GPU line, e.g. E000. Always run it first: if the register window is off, SNEDID turns it on, PRAMIN.COM does not.
2. Without rebooting, run PRAMIN.COM with **exactly your value** (a wrong one writes to random I/O ports):
   ```
   PRAMIN E000
   ```
3. It creates PRAMIN.BIN (1 MB) in the current folder; it overwrites an existing file, so rename it before running it again.
4. Zip it and send me a download link **by private message on VOGONS**, with SNEDID.LOG. Please don't post it publicly: it contains your monitor's serial number and may contain parts of the video BIOS.

A second dump taken right after a clean boot, before any set, makes comparing much easier.

Please also **share this project** on other DOS and retro forums or communities (linking to the VOGONS thread or to this repository): the more cards and monitors, the better.

## How it works

As far as I know, the KDASHARE heap and the way the VBIOS uses it are not publicly documented anywhere, so here is how it works. The register window and PRAMIN are documented by the envytools project, the head registers by the Linux nouveau driver.

**1. Finding the card.** PCI configuration mechanism #1 (ports 0CF8h/0CFCh), vendor 10DEh, class 03h. To find out whether it is the primary adapter: disable its I/O space, read the VGA PEL mask (3C6h), write it back XOR FFh and read it again. If the value hasn't changed, nobody else answers, so this card is the primary one. Restore mask and command register.

**2. Register access from real mode** through the I/O BAR (BAR5, PCI offset 24h):
```
BAR5+00h  read: signature 2469FDB9h, write: master enable  (envytools)
BAR5+04h  bit 0 enables the data port                      (envytools)
BAR5+08h  write the BAR0 register address
BAR5+0Ch  read or write the 32-bit data
```
SNEDID checks the signature and, if the data port is off, turns it on (it stays on until reboot). The VBIOS uses the same ports and keeps the I/O base in a variable in its C000h segment; SNEDID shows it as a cross-check.

**3. PRAMIN.** Registers 700000h-7FFFFFh are a 1 MB window into video memory; register 001700h (VRAM address >> 16) places it. SNEDID uses it as the VBIOS left it.

**4. The KDASHARE heap** is found by its signature on a 16-byte boundary, 7E0000h-7FFFFFh first, then 700000h-7DFFFFh:
```
+00h  "KDAS"
+04h  "HARE"
+08h  version (1800h in Kepler, Pascal, Turing and Ampere VBIOS images)
+0Ch  used bytes, header included
+10h  offset of the first record (usually 40h)
+1Ch  number of records (low 16 bits, at most 512)
Heap size: 32768 bytes (never beyond 800000h)

Record:
+00h  ID
+04h  size in bytes, header included (multiple of 4)
+08h  data
```
Records are contiguous: first offset + sum of all sizes = used bytes. At boot the VBIOS appends records without checking +08h.

**5. EDID records.** One for each monitor the VBIOS has read. The record ID is C0h + the I2C (DDC) port index of the output, as in the VBIOS DCB table. The EDID starts with 00 FF FF FF FF FF FF 00 (usually at record+10h): block 0 at +0, the CEA extension, when stored, at +80h.

**6. How the timing is used.** The native timing comes from the first detailed timing descriptor (18 bytes at +36h of block 0); some VBIOSes (e.g. GeForce 8400 GS) give precedence to the first one in the CEA extension. New values are picked up at the next mode set; above the clock limit for that connection (see the table) the descriptor is discarded, usually in favour of 1280x1024@60.

**7. What SNEDID writes.** The 18-byte descriptor in block 0 and in the CEA extension, with new checksums. set keeps the blanking times and the porch/sync proportions (centering) of the monitor's own timing; B scales them. Before the first change it appends a backup record to KDASHARE, updating used bytes and record count:
```
+00h  "SNBK"
+04h  110h
+08h  ID of the saved EDID record
+0Ch  EDID offset in that record (low word), length (high word)
+10h  original EDID (256 bytes)
```
If it doesn't fit, the backup goes to SNEDID.SAV in the program's folder. reset restores the EDID and removes the backup.
cea=off clears the extension count (byte 126 of block 0) and the extension block. cea=on writes a minimal CEA-861 revision 3 block (no data blocks, one detailed timing copied from block 0), sets byte 126 and, if needed, raises the EDID revision to 1.3.

**8. What is on screen.** The display engine holds the timing of each head in its armed state. SNEDID show reads it, prints it in the "Used" row and says whether the DTD is in use:
```
                             G80 to GF11x   GF119 to Pascal  Volta and later
offset for head n            4 + n*540h     n*300h           8000h + n*400h (*)
vtotal | htotal              610AF8h        640414h          682064h
vsync end | hsync end        610B00h        640418h          682068h
vblank end | hblank end      610AE8h        64041Ch          68206Ch
vblank start | hblank start  610AF0h        640420h          682070h
pixel clock                  610AD0h (kHz)  640450h (Hz)     68200Ch (Hz)
(*) Blackwell: 8000h + n*800h
```
Heads are then matched to the EDID records: first by a cached timing, then by an original one from a backup. A head showing something else (fallback) goes to a record SNEDID has changed, if there is one, otherwise to the first record left without a head.

## Disclaimer

This is beta software, provided "as is", without warranty of any kind. By testing it you accept that you use it entirely at your own risk, whether used properly or improperly, including any unexpected effect (black screen, crash, data loss, damage to hardware or monitor). To the maximum extent permitted by applicable law, I accept no liability.

## Reverse engineering: legal note

SNEDID comes from my own analysis of the video BIOS of graphics cards I own. I have never decompiled it: I only traced it while it was running, with Turbo Debugger under DOS.

- EU: Art. 5(3) of Directive 2009/24/EC lets anyone entitled to use a program observe, study and test how it works, while running it, to determine the ideas and principles behind it, without the rightholder's permission. Contract terms that forbid this are void (Art. 8). The EU Court of Justice (C-406/10, SAS v WPL) ruled that a program's functionality and the format of its data files are not protected by copyright.
- Italy: the corresponding rule is Article 64-ter, paragraph 3, of Law 633/1941.
- I am not an Nvidia employee and I don't know any current or former Nvidia employee; I have not signed any Nvidia NDA; I don't have any Nvidia confidential documentation; and to access the VBIOS of my cards I did not have to accept any licence agreement (EULA) limiting or forbidding reverse engineering.

No VBIOS code or ROM images are distributed, only a description of how things work and my own code. NVIDIA and GeForce are trademarks of NVIDIA Corporation; this project is not affiliated with or endorsed by NVIDIA.

## The story, and what's next

Getting here took about 3 months and at least 60 hours of spare-time reverse engineering with Turbo Debugger. If everything works well, SNEDID will be integrated into [NEWAX](https://github.com/Marco-Pistella/NEWAX). If you'd like to buy me a coffee, you can do it through [GitHub Sponsors](https://github.com/sponsors/Marco-Pistella).

Bug reports, improvements and ideas are very welcome, in the [VOGONS thread][vogons] or as GitHub issues.

## License

[MIT](LICENSE) © Marco Pistella

[vogons]: https://www.vogons.org/viewtopic.php?t=113589
