# PC-FXGA Authoring Software

# "GMAKER" Starter Kit (Ver. 1.0)

# PC-FXGA devices in general

NEC Home Electronics, Ltd.
November 10, 1995

> Translated from `ORIGINAL_JPN/FXGABOAD.WRI` (`ORIGINAL_JPN/PDF/FXGABOAD.pdf`). Notes marked
> **[Translator]** are not in the original.

## Contents

- Chapter 1: Introduction
  - 1.1 PC-FXGA Board overview
  - 1.2 Main functions
- Chapter 2: Operation
  - 2.1 Memory map
  - 2.2 I/O access space
  - 2.3 Address list
  - 2.4 On-board register list
  - 2.5 Keypad interface
  - 2.6 Timer
  - 2.7 Interrupt controller
  - 2.8 Other on-board registers
  - 2.9 Accessing devices with bit-string instructions
  - 2.10 Write buffer
  - 2.11 Controlling the HuC6270 by interrupts

# Chapter 1: Introduction

## 1.1 PC-FXGA Board overview

The PC-FXGA Board carries a V810 CPU and the HuC62 chip set. It consists of a basic part, made up of the DRAM controller, IRQ controller and so on in the gate array, and a debugger support part made up of peripheral circuits. It provides an environment in which programs actually run and can be evaluated as a system.

## 1.2 Main functions

| Section | Contents | Remarks |
|---|---|---|
| MPU | V810 (uPD70732) | 21.47727 MHz RISC 32-bit MPU |
| ROM | EPROM 1 Mbyte | IPL, kanji font, etc. |
| Main memory | MRAM 2 Mbytes | |
| Gate array | G/A (uPD65641) | TIMER, MMC, IOC, ITC, etc. |
| Peripheral memory | KRAM 1 Mbyte | for the HuC6272 |
| | VRAM A 128 Kbytes | for HuC6270#0 |
| | VRAM B 128 Kbytes | for HuC6270#1 |
| | RRAM 16 Kbytes | for the HuC6271 |
| | Display buffer 0, 128 Kbytes | for the HuC6273 |
| | Display buffer 1, 128 Kbytes | for the HuC6273 |
| | Z buffer 128 Kbytes | for the HuC6273 |
| | Texture buffer 1 Mbyte | for the HuC6273 |
| Peripheral devices | HuC6270 x 2 | video display processor |
| | HuC6272 | VDP, SCSI, data transfer sequencer |
| | HuC6271 | image decompression processor |
| | HuC6261 | video color encoder, effector |
| | HuC6230 | sound controller |
| | HuC6273 | 3D processor |

# Chapter 2: Operation

## 2.1 Address list (memory map)

**Memory access space**

| Address | Contents |
|---|---|
| F000_0000 - FFFF_FFFF | ROM (debugger) |
| E800_0000 - EFFF_FFFF | Reserved |
| E000_0000 - E7FF_FFFF | Reserved |
| D000_0000 - DFFF_FFFF | Reserved |
| C000_0000 - CFFF_FFFF | Reserved |
| B000_0000 - BFFF_FFFF | I/O write (for bit-string instructions, below) |
| A000_0000 - AFFF_FFFF | I/O read (for bit-string instructions, below) |
| 9000_0000 - 9FFF_FFFF | Reserved |
| 8000_0000 - 8FFF_FFFF | I/O image (the rest is I/O Reserved) |
| 4000_0000 - 7FFF_FFFF | Reserved |
| 0000_0000 - 3FFF_FFFF | Memory |

**I/O access space**

| Address | Contents |
|---|---|
| 0000_0000 - 3FFF_FFFF | I/O at the bottom, the rest I/O Reserved |
| 8000_0000 - BFFF_FFFF | I/O (image) at the bottom, the rest I/O Reserved |

**For bit-string instructions**

| Address | Device | Direction |
|---|---|---|
| BC00_0000 - BFFF_FFFF | HuC6272 | I/O write |
| B800_0000 - BBFF_FFFF | HuC6270#1 | I/O write |
| B400_0000 - B7FF_FFFF | HuC6270#0 | I/O write |
| B000_0000 - B3FF_FFFF | HuC6261 | I/O write |
| AC00_0000 - AFFF_FFFF | HuC6272 | I/O read |
| A800_0000 - ABFF_FFFF | HuC6270#1 | I/O read |
| A400_0000 - A7FF_FFFF | HuC6270#0 | I/O read |
| A000_0000 - A3FF_FFFF | HuC6261 | I/O read |

## 2.2 I/O access space

Offsets from 0000_0000 for I/O access and from 8000_0000 for memory access.

| Offset | Contents |
|---|---|
| 80_0000 - 3FFF_FFFF (memory access: to BFFF_FFFF) | Reserved |
| 60_0000 - 7F_FFFF | Expansion I/O (Reserved) |
| 50_0000 - 5F_FFFF | HuC6273 |
| 40_0100 - 4F_FFFF | Expansion I/O (Reserved) |
| 40_0000 - 40_00FF | Expansion I/O |
| 1000 - 3F_FFFF | Reserved |
| F00 - FFF | Timer (internal) |
| E00 - EFF | Interrupt (internal) |
| D00 - DFF | Reserved |
| C00 - CFF | SYSTEM control (internal) |
| 800 - BFF | Reserved |
| 700 - 7FF | Soft reset |
| 600 - 6FF | HuC6272 |
| 500 - 5FF | HuC6270#1 |
| 400 - 4FF | HuC6270#0 |
| 300 - 3FF | HuC6261 |
| 200 - 2FF | HuC6271 |
| 100 - 1FF | HuC6230 |
| 000 - 0FF | K port |

## 2.3 Address list

**HuC6230 (8-bit bus)**

| Register | Name | I/O access | Memory access | R/W |
|---|---|---|---|:-:|
| PSG channel select | IO_SB_CHSEL | 0000_0100 | 8000_0100 | W |
| PSG main volume | IO_SB_MVOL | 0000_0102 | 8000_0102 | W |
| Frequency, fine | IO_SB_FRQL | 0000_0104 | 8000_0104 | W |
| Frequency, coarse | IO_SB_FRQH | 0000_0106 | 8000_0106 | W |
| Channel on, DDA, channel volume | IO_SB_CHVOL | 0000_0108 | 8000_0108 | W |
| L/R volume | IO_SB_PAN | 0000_010A | 8000_010A | W |
| Waveform | IO_SB_WAVE | 0000_010C | 8000_010C | W |
| Noise enable, noise frequency | IO_SB_NOISE | 0000_010E | 8000_010E | W |
| LFO frequency | IO_SB_LFOFRQ | 0000_0110 | 8000_0110 | W |
| LFO control | IO_SB_LFOCR | 0000_0112 | 8000_0112 | W |
| ADPCM reset, sampling frequency switch | IO_SB_ADP_CR | 0000_0120 | 8000_0120 | W |
| ADPCM #0 L volume | IO_SB_ADP_VOLL0 | 0000_0122 | 8000_0122 | W |
| ADPCM #0 R volume | IO_SB_ADP_VOLR0 | 0000_0124 | 8000_0124 | W |
| ADPCM #1 L volume | IO_SB_ADP_VOLL1 | 0000_0126 | 8000_0126 | W |
| ADPCM #1 R volume | IO_SB_ADP_VOLR1 | 0000_0128 | 8000_0128 | W |
| PCM L volume | IO_SB_PCM_VOLL | 0000_012A | 8000_012A | W |
| PCM R volume | IO_SB_PCM_VOLR | 0000_012C | 8000_012C | W |

**HuC6271 (8-bit bus)**

| Register | Name | I/O access | Memory access | R/W |
|---|---|---|---|:-:|
| Horizontal scroll, low | IO_RA_SCROLL | 0000_0200 | 8000_0200 | W |
| Horizontal scroll, high | IO_RA_SCROLLH | 0000_0202 | 8000_0202 | W |
| Optional functions | IO_RA_CR | 0000_0204 | 8000_0204 | W |
| NRL block Y DC component | IO_RA_NRLY | 0000_0208 | 8000_0208 | W |
| NRL block U DC component | IO_RA_NRLU | 0000_020C | 8000_020C | W |
| NRL block V DC component | IO_RA_NRLV | 0000_0210 | 8000_0210 | W |
| Horizontal sync adjustment | IO_RA_HSYNC | 0000_0214 | 8000_0214 | W |

**HuC6261 and HuC6270 (16-bit bus)**

| Device | Register | Name | I/O access | Memory access | R/W |
|---|---|---|---|---|:-:|
| HuC6261 | Address | IO_NT_AR | 0000_0300 | 8000_0300 | W |
| | Status | IO_NT_SR | 0000_0300 | 8000_0300 | R |
| | Data | IO_NT_DR | 0000_0304 | 8000_0304 | R/W |
| HuC6270#0 | Address | IO_70A_AR | 0000_0400 | 8000_0400 | W |
| | Status | IO_70A_SR | 0000_0400 | 8000_0400 | R |
| | Data | IO_70A_DR | 0000_0404 | 8000_0404 | R/W |
| HuC6270#1 | Address | IO_70B_AR | 0000_0500 | 8000_0500 | W |
| | Status | IO_70B_SR | 0000_0500 | 8000_0500 | R |
| | Data | IO_70B_DR | 0000_0504 | 8000_0504 | R/W |

HuC6270#0 is connected to VDA (lower) of the HuC6261 and HuC6270#1 to VDB (upper).

> **[Translator]** "Lower" and "upper" are as printed here. The HuC6261 manual (2.3.2) calls the chip on VDA the preferred, upper one in its bit diagram.

**HuC6272 (32-bit bus, 16 + 16) and main memory**

| Register | Name | I/O access | Memory access | R/W |
|---|---|---|---|:-:|
| Address, low | IO_KING_AR | 0000_0600 | 8000_0600 | W |
| Address, high | IO_KING_AR | 0000_0602 | 8000_0602 | W |
| Status, low | IO_KING_SR | 0000_0600 | 8000_0600 | R |
| Status, high | IO_KING_SRH | 0000_0602 | 8000_0602 | R |
| Data, low | IO_KING_DR | 0000_0604 | 8000_0604 | R/W |
| Data, high | IO_KING_DRH | 0000_0606 | 8000_0606 | R/W |
| Main memory (MRAM, 32-bit bus) | | - | 0000_0000 - 001F_FFFF | R/W |

**HuC6273 (16-bit bus)**

| Register | I/O access | Memory access | R/W |
|---|---|---|:-:|
| Command FIFO port | 0050_0000 | 8050_0000 | W/O |
| Command FIFO port | 0050_0002 | 8050_0002 | W/O |
| Command FIFO status register | 0050_0000 | 8050_0000 | R/O |
| Command FIFO status register | 0050_0002 | 8050_0002 | R/O |
| Command FIFO control | 0050_0004 | 8050_0004 | R/W |
| CMT bank select register | 0050_0006 | 8050_0006 | R/W |
| CMT start address register | 0050_0008 | 8050_0008 | R/W |
| CMT byte count register | 0050_000A | 8050_000A | R/W |
| Interrupt mask register | 0050_000C | 8050_000C | R/W |
| Interrupt clear register | 0050_000E | 8050_000E | W/O |
| Interrupt status register | 0050_0010 | 8050_0010 | R/W |
| Read back register | 0050_0012 | 8050_0012 | R/W |
| Horizontal timing register | 0050_0014 | 8050_0014 | R/W |
| Vertical timing register | 0050_0016 | 8050_0016 | R/W |
| SCT address Hi | 0050_0018 | 8050_0018 | R/W |
| Sprite control register | 0050_001A | 8050_001A | R/W |
| CD result register 0 | 0050_001C | 8050_001C | R/W |
| CD result register 1 | 0050_001E | 8050_001E | R/W |
| SP window clip X left | 0050_0020 | 8050_0020 | R/W |
| SP window clip Y top | 0050_0022 | 8050_0022 | R/W |
| SP window clip X right | 0050_0024 | 8050_0024 | R/W |
| SP window clip Y bottom | 0050_0026 | 8050_0026 | R/W |
| Misc. status register | 0050_0028 | 8050_0028 | R/W |
| Error status register | 0050_002A | 8050_002A | R/O |
| Display control register | 0050_002C | 8050_002C | R/W |
| Status control register | 0050_002E | 8050_002E | W/O |
| Config register | 0050_002E | 8050_002E | R/O |
| TE code control register | 0050_0030 | 8050_0030 | R/W |
| TE code address register | 0050_0032 | 8050_0032 | R/O |
| reserved | 0050_0034 - 0050_003A | 8050_0034 - 8050_003A | - |
| Raster hit register | 0050_003C | 8050_003C | R/W |
| reserved | 0050_003E | 8050_003E | - |
| PE test register | 0050_0040 | 8050_0040 | R/W |
| Memory test register | 0050_0042 | 8050_0042 | R/W |
| result register[n], n = 0 to 15 | 0050_0060 + 2n | 8050_0060 + 2n | R/O |
| Texture map buffer direct access, pack mode (64 Kbyte space) | 0051_0000 - 0051_FFFE | 8051_0000 - 8051_FFFE | R/W |
| Texture map buffer direct access, unpack mode (128 Kbyte space) | 0052_0000 - 0052_FFFE | 8052_0000 - 8052_FFFE | R/W |

> **[Translator]** 0052_0000 - 0052_FFFE is 64 Kbytes, not the 128 Kbytes the original states.

**Debugger**

| Device | Bus | Register | I/O access | Memory access | R/W |
|---|:-:|---|:-:|---|:-:|
| DBPIO | 8 | Debugger parallel port, A2 = A1 = 0 | - | F800_0000 | R/W |
| | | Debugger parallel port, A2 = 0, A1 = 1 | - | F800_0002 | R/W |
| | | Debugger parallel port, A1 = 0, A2 = 1 | - | F800_0004 | R/W |
| ROM | 16 | Debugger and IPL ROM (an image every 1 Mbyte) | - | FF00_0000 - FFFF_FFFF | R |

## 2.4 On-board register list

Addresses are for I/O access. For memory access add 8000_0000. Bits not listed are unused (shaded in the original).

| R/W | Address | Register | Name | Bits |
|:-:|---|---|---|---|
| W | 0000_0000 | K port #0 control | IO_K0_CR | 2 IOS, 1 MOD, 0 TRG |
| R | 0000_0000 | K port #0 status | IO_K0_SR | 3 END, 2 IOS, 1 MOD, 0 TRG |
| R/W | 0000_0040 | K port #0 data, low | IO_K0_DATA | 15-0 KEY DATA D0-D15 |
| R/W | 0000_0042 | K port #0 data, high | IO_K0_DH | 15-0 KEY DATA D16-D31 |
| W | 0000_0080 | K port #1 control | IO_K1_CR | 2 IOS, 1 MOD, 0 TRG |
| R | 0000_0080 | K port #1 status | IO_K1_SR | 3 END, 2 IOS, 1 MOD, 0 TRG |
| R/W | 0000_00C0 | K port #1 data, low | IO_K1_DATA | 15-0 KEY DATA D0-D15 |
| R/W | 0000_00C2 | K port #1 data, high | IO_K1_DH | 15-0 KEY DATA D16-D31 |
| R/W | 0000_0700 | Expansion bus reset | IO_IO_RESET | 0 ERST |
| R | 0000_0C00 | HuC6270#0 address hold | IO_IO_7AR_A | 3-0 HuC6270#0 AR |
| R | 0000_0C40 | HuC6270#1 address hold | IO_IO_7AR_B | 3-0 HuC6270#1 AR |
| R/W | 0000_0C80 | Backup memory access enable | IO_IO_BKUP | 1 CARD, 0 BRAM |
| R | 0000_0CC0 | uPD65641 version | IO_IO_VERSION | 3-0 version number |
| W | 0000_0E00 | Address error clear | IO_ADRERR_CLR | 15-0 (dummy) AERR clear |
| R | 0000_0E00 | Interrupt status | IO_IRQ_STAT | 7 AER, 6 TMI, 5 INT (spare), 4 INTKP, 3 INT7A, 2 INT72, 1 INT7B, 0 INT73 |
| R/W | 0000_0E40 | Interrupt mask | IO_IRQ_MASK | 7 AER, 6 TMI, 5 INT (spare), 4 INTKP, 3 INT7A, 2 INT72, 1 INT7B, 0 INT73 |
| R/W | 0000_0E80 | Interrupt level setting 0 | IO_IRQ_LEVELL | 11-9 INT7A, 8-6 INT72, 5-3 INT7B, 2-0 INT73 |
| R/W | 0000_0EC0 | Interrupt level setting 1 | IO_IRQ_LEVELH | 8-6 INTTM, 5-3 INTEX, 2-0 INTKP |
| R/W | 0000_0F00 | Timer control / status | IO_TIMER_TCR | 2 TIREQ, 1 TEN, 0 TIEN |
| R/W | 0000_0F80 | Timer initial value | IO_TIMER_TMR | 15-0 TIMER value |
| R | 0000_0FC0 | Timer down counter | IO_TIMER_DWC | 15-0 TIMER value |

## 2.5 Keypad interface

This is the interface to the standard pad and other devices. It has two independent ports, and a different kind of device can be connected to each. Data is 32 bits, with a 4-bit signature set for each kind of device, so the connected device can be identified.

### Registers

**(1) K port control register (IO_K0_CR / IO_K1_CR)**

Requests a transfer from the pad or other device on the port. It also sets the direction and the reset of selectors such as taps.

| Bit | 15-3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|
| Field | - | IOS | MOD | TRG |

**(2) K port status register (IO_K0_SR / IO_K1_SR)**

Reads the state of the transfer.

| Bit | 15-4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | - | END | IOS | MOD | TRG |

- **a. TRG (BIT_K_TRG):** transfer request. Writing 1 starts a transfer. It is cleared when the transfer ends.
- **b. MOD (BIT_K_MOD):** if a transfer is requested with this bit 1, a clear signal is sent to the tap or similar device.
- **c. IOS (BIT_K_IOS):** on a transfer request, 0 = output, 1 = input.
- **d. END (BIT_K_END):** the transfer has ended. Normally a K port transfer-end interrupt is issued at the end of a transfer. Reading the K port data register clears the interrupt and this bit together.

The control register can only be written when TRG and END in the status register are both 0.

**(3) K port data register, low (IO_K0_DL / IO_K1_DL)**

Reads and writes the lower 16 bits of the K port data. Reading it clears the K port transfer-end interrupt and the END bit of the status register.

**(4) K port data register, high (IO_K0_DH / IO_K1_DH)**

Reads and writes the upper 16 bits of the K port data.

The data registers can only be read or written when TRG in the status register is 0.

> **[Translator]** The text calls the low register IO_K0_DL / IO_K1_DL, the tables IO_K0_DATA / IO_K1_DATA.

### Contents of the transfer data

Bits D31-D28 hold the signature of the device, which identifies what is connected.

**(1) Standard pad (signature 15)**

| Bit | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | 0 | SW2 | 0 | SW1 | Left | Down | Right | Up | Run | Sel | VI | V | IV | III | II | I |

| Bit | 31 | 30 | 29 | 28 | 27-16 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | 1 | 1 | 1 | 1 | undefined |

**(2) Mouse (signature 13)**

| Bit | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | X7 | X6 | X5 | X4 | X3 | X2 | X1 | X0 | Y7 | Y6 | Y5 | Y4 | Y3 | Y2 | Y1 | Y0 |

| Bit | 31 | 30 | 29 | 28 | 27-18 | 17 | 16 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | 1 | 1 | 0 | 1 | undefined | SW R | SW L |

SW-L and SW-R: "1" = switch pressed, "0" = normal.

Direction of movement: left is X-, right is X+, up (away from you) is Y-, down (toward you) is Y+.

Count range of the mouse's internal counter, for both X and Y:

| Count | Under | -127 | to | -1 | 0 | +1 | to | +127 | Over |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Data | 81 | 81 | to | FF | 00 | 01 | to | 7F | 7F |

**(3) Multitap (signature 14)**

| Bit | 31 | 30 | 29 | 28 | 27-0 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | 1 | 1 | 1 | 0 | undefined |

Do the first data transfer in the mode with multitap clear, and the following ones in the mode without it. For a tap that takes up to four devices, the fifth read returns the multitap signature above ($Exxxxxxx).

Rules:

1. Software that does not support the multitap must do a multitap clear for every data read (write).
2. Software that supports the multitap (\*) must read the multitap signature on every data read (write).

\* Applies to every multitap sold for the PC-FX (those with 2 to 5 pad connectors).

## 2.6 Timer

There is one 16-bit down counter. One count is the system clock (42.95454 MHz) divided by 30, that is 1.431818 MHz. Interrupts can be generated at intervals of about 698 ns to about 46 ms.

**(1) Timer control / status register (IO_TIMER_TCR)**

| Bit | 15-3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|
| Field | - | TIREQ | TEN | TIEN |

- **a. TIEN:** timer interrupt enable. When it is 1, a timer interrupt is generated when TIREQ becomes 1. It is 0 after reset, and no interrupt occurs.
- **b. TEN:** timer count enable. The timer counts down while it is 1. Changing it from 0 to 1 loads the count from the initial value register into the down counter and starts the countdown.
- **c. TIREQ:** timer interrupt request. Set to 1 when the counter borrows. Clear it to 0 to release the timer interrupt.

Setting TIEN, TEN and TIREQ all to 1 causes a timer interrupt.

**(2) Timer initial value register (IO_TIMER_TMR)**

| Bit | 15-0 |
|---|:-:|
| Field | TIMER value |

Sets the timer count. Do not set 0: it borrows immediately.

**(3) Timer down counter (IO_TIMER_DWC)**

| Bit | 15-0 |
|---|:-:|
| Field | TIMER value |

Counts down while TEN is 1. When it borrows, it reloads the count from the initial value register and goes on counting. The accuracy of a read is -1 count, +0 counts (it is never off in the + direction).

## 2.7 Interrupt controller

Receives interrupts from the peripheral ICs, the timer interrupt and the address error interrupt, and lets you mask them and change their levels.

**(1) Address error clear register (IO_ADRERR_CLR)**

| Bit | 15-0 |
|---|:-:|
| Field | (dummy) AERR clear |

Writing to this register releases the address error interrupt.

An address error is the interrupt issued when the V810 detects a wrongly aligned address in a load, store or I/O instruction.

**(2) Interrupt status register (IO_IRQ_STAT)**

| Bit | 15-8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | - | AER | TMI | INTEX | INTKP | INT7A | INT72 | INT7B | INT73 |

Shows the state of each interrupt signal at the time of the read. A bit is 1 while its signal (interrupt) is active.

**(3) Interrupt mask register (IO_IRQ_MASK)**

| Bit | 15-7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | - | TMI | INTEX | INTKP | INT7A | INT72 | INT7B | INT73 |

Masks the interrupts from each signal. To enable an interrupt, its bit must be cleared to 0. After reset every source is masked. Masked interrupts still show in the interrupt status register.

> **[Translator]** The list in 2.4 also shows bit 7 (AER) in this register; the table here does not.

**(4) Interrupt level setting register 0 (IO_IRQ_LEVELL)**

| Bit | 15-12 | 11-9 | 8-6 | 5-3 | 2-0 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | - | INT7A | INT72 | INT7B | INT73 |

**(5) Interrupt level setting register 1 (IO_IRQ_LEVELH)**

| Bit | 15-9 | 8-6 | 5-3 | 2-0 |
|---|:-:|:-:|:-:|:-:|
| Field | - | INTTM | INTEX | INTKP |

These set the CPU interrupt level of each interrupt:

| Interrupt level | INT F | INT E | INT D | INT C | INT B | INT A | INT 9 | INT 8 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Value | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |

Initial values after reset:

| Interrupt | INT73 | INT7B | INT72 | INT7A | INTKP | INTEX | INTTM |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Value | 7 | 6 | 5 | 4 | 3 | 2 | 1 |

The levels can only be changed while every interrupt is masked in the interrupt mask register.

> **[Translator]** The sample program in 2.11.2 uses other assignments: KING at level F, 70B at E, 70A at D, KP at B, TIMER at 9.

## 2.8 Other on-board registers

### 2.8.1 Expansion bus reset register (IO_IO_RESET)

| Bit | 15-1 | 0 |
|---|:-:|:-:|
| Field | - | ERST |

Issues the reset signal to the expansion bus and the backup memory expansion bus.

- **a. ERST:** expansion bus reset. While this bit is 1, the reset signals of the expansion bus and the backup memory expansion bus are active. To reset a device on the bus, the bit must stay 1 for as long as that device needs.

### 2.8.2 HuC6270 address hold registers

These hold what was last written to the AR of each HuC6270. Save them at the start of an interrupt and write them back to the AR of each HuC6270 at the end, and the HuC6270 can be accessed both during interrupts and in normal processing. Internal registers of the HuC6270 such as the VRAM write address cannot be saved, so take care.

- **HuC6270#0 address hold register (IO_IO_7AR_A):** bits 3-0, the last write to the AR of HuC6270#0.
- **HuC6270#1 address hold register (IO_IO_7AR_B):** bits 3-0, the last write to the AR of HuC6270#1.

### 2.8.3 Backup memory access enable register (IO_IO_BKUP)

| Bit | 15-2 | 1 | 0 |
|---|:-:|:-:|:-:|
| Field | - | CARD | BRAM |

- **a. BRAM:** internal backup memory access enable. With 1, the internal backup memory can be read and written. 0 after reset.
- **b. CARD:** external backup memory access enable. With 1, the external backup memory can be read and written. 0 after reset.

### 2.8.4 G/A (uPD65641) version register (IO_IO_VERSION)

| Bit | 15-4 | 3-0 |
|---|:-:|:-:|
| Field | - | Version No. |

Reads the version number of the gate array.

## 2.9 Accessing devices with bit-string instructions

Block transfers can be done by accessing the memory access address of a device with the bit-string transfer instructions of the V810 MPU. This only reads from or writes to the device, so its address and so on must be set beforehand.

Example, writing to the VRAM of HuC6270#0:

1. Set MAWR in the AR of HuC6270#0.
2. Set the address in the DR of HuC6270#0.
3. Set VWR in the AR of HuC6270#0.
4. Set r26 and r27 of the V810 to zero, r28 to the number of transfer bytes x 16, r29 to $A400_0000, the memory access address of HuC6270#0, and r30 to the address of the data to transfer.
5. Execute the MOVBSU instruction.

If an interrupt occurs during the transfer and changes the settings of the device, the transfer may not work as expected.

> **[Translator]** Two values here look like errors in the original. Bit-string lengths are in bits, so bytes would be x 8 (x 16 suits a count of halfwords). The memory map in 2.1 gives A000_0000 - AFFF_FFFF for reads and B000_0000 - BFFF_FFFF for writes, which would make the write address $B400_0000.

Cautions about V810 bit-string instructions:

- When the data is not on a word boundary, a bit-string write can write up to 3 bytes too many on the destination side. It tries to write the original values back to the extra bytes.
- When the data is not on a word boundary, a bit-string read can cause read cycles for up to 3 extra bytes.

## 2.10 Write buffer

A normal I/O write takes 6 cycles. There is a one-stage write buffer for the HuC6230, HuC6261, HuC6270, HuC6271 and HuC6272. When the buffer is empty, a write to one of these devices releases the CPU with 0 WAIT (2 cycles).

## 2.11 Controlling the HuC6270 by interrupts

The registers for displaying the background and sprites and for the scroll position change as soon as they are written, and the setting takes effect from the next raster. To make a setting take effect from the next display frame instead, set it in the handler of the vertical blanking start interrupt.

If the interrupt handler accesses the HuC6270, it must save the value of the HuC6270's AR register at the start and restore it at the end. Use the HuC6270 address hold registers for this. They always hold the value written to the AR register of the HuC6270 and are read-only: IO_IO_7AR_A for HuC6270 #0 and IO_IO_7AR_B for HuC6270 #1.

| Value written to the HuC6270 AR | | Value of the address hold register |
|---|---|:-:|
| _70_MAWR $00 | Memory address write | $00 |
| _70_MARR $01 | Memory address read | $01 |
| _70_VWR $02 | VRAM data write | $02 |
| _70_VRR $02 | VRAM data read | $02 |
| _70_CR $05 | Control | $05 |
| _70_RCR $06 | Raster detection | $06 |
| _70_BXR $07 | BG X scroll | $07 |
| _70_BYR $08 | BG Y scroll | $08 |
| _70_MWR $09 | Memory width | $09 |
| _70_HSR $0a | Horizontal sync | $0a |
| _70_HDR $0b | Horizontal display | $0b |
| _70_VPR $0c | Vertical sync | $0c |
| _70_VDW $0d | Vertical display | $0d |
| _70_VCR $0e | Vertical display end position | $0e |
| _70_DCR $0f | DMA control | $0f |
| _70_SOUR $10 | DMA source address | undefined (note 1) |
| _70_DESR $11 | DMA destination | undefined (note 1) |
| _70_LENR $12 | DMA block length | undefined (note 1) |
| _70_DVSSR $13 | DMA VRAM-SATB source | $03 (note 2) |

- **Note 1:** VRAM-VRAM DMA is only valid in burst mode and is only used in special cases, so the address hold registers do not support its registers. When you use VRAM-VRAM DMA, see 2.11.1.
- **Note 2:** after _70_DVSSR ($13) is written to the AR, the address hold register reads $03. $03 is never written to the AR, so it stands for _70_DVSSR. If you read $03 from the address hold register, the value to write back to the AR is $13.

### 2.11.1 When using VRAM-VRAM DMA

The address hold registers do not support the VRAM-VRAM DMA registers, so care is needed when an interrupt handler controls the HuC6270 with them. Access _70_SOUR, _70_DESR and _70_LENR with interrupts disabled. An example:

```asm
; Sample program: controlling the HuC6270 when using its VRAM-VRAM DMA
;
      include c62dev.sh
      include v93.sh
      include sup.sh
;
      .text
;
      public set_70_dma_sour
      public set_70_dma_desr
      public set_70_dma_lenr
;
;------------------------------------------------------------
; Set the DMA source VRAM address
; void set_70_dma_sour(u_short dma_sour,int devno)
; ra0: u_short dma_sour DMA source VRAM address
; ra1: int devno        HuC6270 #0 , #1 selection
;
set_70_dma_sour:
                mov.w      #_70_SOUR,at
                jr         set_70_dma

;------------------------------------------------------------
; Set the DMA destination VRAM address
; void set_70_dma_desr(u_short dma_desr,int devno)
; ra0: u_short dma_desr DMA destination VRAM address
; ra1: int devno        HuC6270 #0 , #1 selection
;
set_70_dma_desr:
                mov.w      #_70_DESR,at
                jr         set_70_dma
;------------------------------------------------------------
; Set the DMA block length and start the DMA (this is what triggers the transfer)
; void set_70_dma_lenr(u_short dma_lenr,int devno)
; ra0: u_short dma_lenr DMA block length
; ra1: int devno        HuC6270 #0 , #1 selection
;
set_70_dma_lenr:
                mov.w      #_70_LENR,at
;
set_70_dma:
                mov.w      #IO_70A,rg0
                cmp        zero,ra1
                beq        set_70_dma_0
                mov.w      #IO_70B,rg0
set_70_dma_0:
                stsr       psw,rg1         ; IRQ disabled/enabled state at the call
                ori        #$1000,rg1,rg2
                ldsr       rg2,psw            ; Disable IRQs
                out.h      at,DEV_70_AR(rg0)
                out.h      ra0,DEV_70_DR(rg0)
                ldsr       rg1,psw            ; Restore the IRQ disabled/enabled state
                rts
;
;------------------------------------------------------------
```

### 2.11.2 Sample program for controlling the HuC6270 by interrupts

This sample shows how the HuC6270 is actually controlled by interrupts. When you use the library function sat_trans_trg(), use an interrupt handler like the one below.

```c
/*
 * Standard interrupt setup sample program
*/

#include <v93.h>

/* Declare the entry addresses of the interrupts */
extern void _dint0(void);
extern void _dint1(void);
extern void _dint2(void);
extern void _dint3(void);

/* Declare the interrupt-related subroutines */
extern void irq_on(void);
extern void disp_mode(int mode);
extern void irq_wait(void);

      /* Disable CPU interrupts */
      irq_disable();

      /* Set the interrupt mask and priorities in the interrupt controller, and
         set the entry address of each interrupt in the interrupt vectors */
      set_irq_mask(0x7f);
      set_irq_vector(&_dint0,  IRQ_LEVELF); /* KING     */
      set_irq_prio(IRQ_PRIOF,  IRQ_KING);
      set_irq_vector(&_dint1,  IRQ_LEVELE); /* 70B      */
      set_irq_prio(IRQ_PRIOE,  IRQ_70B);
      set_irq_vector(&_dint2,  IRQ_LEVELD); /* 70A      */
      set_irq_prio(IRQ_PRIOD,  IRQ_70A);
      set_irq_vector(&int_pad, IRQ_LEVELB); /* KP       */
      set_irq_prio(IRQ_PRIOB,  IRQ_KP);
      set_irq_vector(&_dint3,  IRQ_LEVEL9); /* TIMER    */
      set_irq_prio(IRQ_PRIO9,  IRQ_TIMER);

      /* Unmask the interrupts in the interrupt controller
        (interrupts that are not used can stay masked) */
      reset_irq_mask(BIT_IRQM_7B|BIT_IRQM_7A|BIT_IRQM_KP|BIT_IRQM_KING);

      /* Initialize and set up the HuC6270 and so on here */

      disp_mode(1);        /* HuC6270 to display-on mode */
      irq_on();            /* HuC6270 vertical blanking interrupt on */
      irq_enable();        /* Enable CPU interrupts */
      irq_wait();          /* Wait for the next HuC6270 vertical blanking period */
```

```asm
; Standard HuC6270 vertical blanking interrupt handler, sample program
;
      include c62dev.sh
      include v93.sh
      include sup.sh
;
      .text
;
      public     _dint1
      public     _dint2
      public     irq_on
      public     disp_mode
      public     irq_wait
      public     cpu_irq_enable
;
; Structure that holds the scroll coordinates
;
sup_ds           struct
m_bxr0           ds        2
m_bxr1           ds        2
m_byr0           ds        2
m_byr1           ds        2
                 align     4
                 ends
;
;
;------------------------------------------------------------
; HuC6270 #0 interrupt address
_dint2:
; HuC6270 #1 interrupt address
_dint1:
;
; Save all registers
      addi       #-(4*4),sp,sp
      st.w       link,0*4(sp)
      stsr       eipc,link
      st.w       link,1*4(sp)
      stsr       eipsw,link
      st.w       link,2*4(sp)
      st.w       at,3*4(sp)
      push       ra0-rg9,ut
;
; Call the interrupt processing
      jal        vblank_irq
;
; Restore all registers
      pop        ra0-rg9,ut
      ld.w       3*4(sp),at
      ld.w       2*4(sp),link
      ldsr       link,eipsw
      ld.w       1*4(sp),link
      ldsr       link,eipc
      ld.w       0*4(sp),link
      addi       #4*4,sp,sp
      reti
;

;------------------------------------------------------------

; Vertical blanking interrupt processing for HuC6270 #0 and #1
vblank_irq:
                 push       link
;
; Dummy read of the HuC6270 #1 status
                 in.h       IO_70B_SR,zero
;
; Save the address registers of HuC6270 #0 and #1
                 in.h       IO_IO_7AR_A,rg0
                 andi       #$0f,rg0,rg0
                 st.h       rg0,ar70_a(zero)
                 in.h       IO_IO_7AR_B,rg0
                 andi       #$0f,rg0,rg0
                 st.h       rg0,ar70_b(zero)
;
; Do nothing if the interrupt came during the display period
; (its cause is not the start of vertical blanking)
                 in.h       IO_70A_SR,rg0
                 andi       #$20,rg0,rg0         ;Check v-blank bit
                 jeq        vblank_irq_skip
;
; Operate HuC6270 #0 and #1 according to the display on/off state.
                 mov        #disp_f,rg9
                 ld.w       (rg9),rg0
                 cmp        #0,rg0
                 bne        irq_disp_on
;
; Display-off mode: hide the background and sprites
                 mov        #_70_CR,rg0
                 out.h      rg0,IO_70A_AR
                 out.h      rg0,IO_70B_AR
                 ld.h       m_70_reg+cr70+_70a_(zero),rg0
                 ld.h       m_70_reg+cr70+_70b_(zero),rg1
                 andi       #~$c0,rg0,rg0              ;reset SB BB bit
                 andi       #~$c0,rg1,rg1              ;reset SB BB bit
                 st.h       rg0,m_70_reg+cr70+_70a_(zero)
                 st.h       rg1,m_70_reg+cr70+_70b_(zero)
                 out.h      rg0,IO_70A_DR
                 out.h      rg1,IO_70B_DR
                 jr         vblank_irq_end
;
; Display-on mode: show the background and sprites
irq_disp_on:
                 mov        #_70_CR,rg0
                 out.h      rg0,IO_70A_AR
                 out.h      rg0,IO_70B_AR
                 ld.h       m_70_reg+cr70+_70a_(zero),rg0
                 ld.h       m_70_reg+cr70+_70b_(zero),rg1
                 ori        #$c0,rg0,rg0             ;set SB BB bit
                 ori        #$c0,rg1,rg1             ;set SB BB bit
                 st.h       rg0,m_70_reg+cr70+_70a_(zero)
                 st.h       rg1,m_70_reg+cr70+_70b_(zero)
                 out.h      rg0,IO_70A_DR
                 out.h      rg1,IO_70B_DR

;

; Only in display-on mode, set the background scroll registers
;set scroll
                 mov        #sup_scrol,rg8
                 mov        #_70_BXR,rg0
                 out.h      rg0,IO_70A_AR
                 out.h      rg0,IO_70B_AR
                 ld.h       m_bxr0(rg8),rg0
                 ld.h       m_bxr1(rg8),rg1
                 out.h      rg0,IO_70A_DR
                 out.h      rg1,IO_70B_DR

                 mov        #_70_BYR,rg0
                 out.h      rg0,IO_70A_AR
                 out.h      rg0,IO_70B_AR
                 ld.h       m_byr0(rg8),rg0
                 ld.h       m_byr1(rg8),rg1
                 out.h      rg0,IO_70A_DR
                 out.h      rg1,IO_70B_DR
;
; Update the interrupt counter
vblank_irq_end:
                 mov        #irq_count,rg8
                 ld.h       (rg8),rg0
                 add        #1,rg0
                 st.h       rg0,(rg8)
;
; Restore the address registers of HuC6270 #0 and #1
                 ld.h       ar70_a(zero),rg0
                 cmp        #3,rg0
                 bne        vblank_ar70a_ok
                 mov        #$13,rg0
vblank_ar70a_ok:
                 out.h      rg0,IO_70A_AR
                 ld.h       ar70_b(zero),rg1
                 cmp        #3,rg1
                 bne        vblank_ar70b_ok
                 mov        #$13,rg1
vblank_ar70b_ok:
                 out.h      rg1,IO_70B_AR
;
; End of the interrupt processing
vblank_irq_skip:
                 pop        link
                 rts
;
;------------------------------------------------------------
; Enable the vertical blanking start interrupt of HuC6270 #0.
;void irq_on();
irq_on:
                 ld.h       m_70_reg+cr70+_70a_(zero),rg0
                 ori        #8,rg0,rg0               ;v-blank irq on
                 st.h       rg0,m_70_reg+cr70+_70a_(zero)
                 mov        #_70_CR,rg2
                 out.h      rg2,IO_70A_AR
                 out.h      rg0,IO_70A_DR
                 in.h       IO_70A_SR,zero                 ;dummy read
                 in.h       IO_70B_SR,zero                 ;dummy read
                 in.h       IO_KING_SR,zero
;dummy read
                 rts

;------------------------------------------------------------

; Wait for a vertical blanking interrupt
;void irq_wait(void);
irq_wait:
                 mov        #irq_count,rg1
                 ld.h       (rg1),rg0
irq_wait_l:
                 ld.h       (rg1),rg2
                 cmp        rg0,rg2
                 beq        irq_wait_l
                 rts
;------------------------------------------------------------
; Set the display mode of HuC6270 #0 and #1
; For display off, wait for the next vertical blanking and do not return until the display is off
;void disp_mode(int mode);
;     mode       DISP_OFF 0
;                DIP_ON  not 0
disp_mode:
                 mov        #disp_f,rg1
                 st.b       ra0,(rg1)
                 cmp        #0,ra0
                 beq        irq_wait
                 rts
;------------------------------------------------------------
                 .data
;
                 public     irq_count
                 public     sup_scrol
;
                 align      4
;
; Work area: display mode
disp_f           dw         0
;
; Work area: background scroll position
sup_scrol        ds         sup_ds
;
                 align      2
;
; Work area: interrupt counter
irq_count        dh         0
;
;------------------------------------------------------------
                 seg        zseg
                 align      2
;
; Work area: HuC6270 address registers saved when an interrupt occurs
ar70_a           dh         0
ar70_b           dh         0
;------------------------------------------------------------
```

## Copyright and registered trademarks

- This technical document is part of the software development tools for the PC-FXGA. Do not use it for any purpose other than developing software for the PC-FX and PC-FXGA.
- Hudson Soft Co., Ltd. accepts no responsibility or liability for any damage, direct or indirect, resulting from the use of this technical document.
- Hudson Soft Co., Ltd. does not answer questions directly about the contents of this technical document or anything else. Please refrain from making inquiries.
- Before using this technical document, please read the "Software Terms of Use" carefully.
- The copyright of this technical document is held by Hudson Soft Co., Ltd.

(C)1995 HUDSON SOFT
