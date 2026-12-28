# PC-FXGA Authoring Software

# "GMAKER" Starter Kit (Ver. 1.0)

# Device: the gate array

NEC Home Electronics, Ltd.
November 10, 1995

> Translated from `ORIGINAL_JPN/FXGA_GA.WRI` (`ORIGINAL_JPN/PDF/FXGA_GA.pdf`). Notes marked
> **[Translator]** are not in the original.

## Contents

- Chapter 1: Memory control unit, details (MMC)
- Chapter 2: Timer control unit (TMC)
  - 2.1 Timer control unit, details (TMC)
- Chapter 3: Interrupt control unit (ITC)
  - 3.1 Interrupt control unit, details (ITC)
- Chapter 4: Expansion bus access control unit (EBC)
- Chapter 5: K port control unit (KPC)
- Address list (memory map)
- I/O access space, details
- Internal registers

# Chapter 1: Memory control unit, details (MMC)

**Structure**

1. MM access control circuit
2. ROM control circuit

**Functions**

### 1. MM access control circuit

- Address and data width
  - Address: 00000000H to 00FFFFFFH (16 Mbytes at most; this differs from the product specification)
  - Data width: 32 bits
- Access time
  - With high-speed page mode: 2 clocks (0 WAIT)
  - Without high-speed page mode: 5 clocks (3 WAIT)
- Switching the access mode: DRAM is normally accessed in high-speed page mode. High-speed page mode is released only in these cases:
  - the row address misses
  - the specified time for the "L" width of RAS would be exceeded

### 2. ROM control circuit

- Address and data width
  - Address: F0000000 to FFFFFFFF (MEM), with an image every 1 Mbyte
  - Data width: 16 bits
- Access time: 4 clocks (2 WAIT)

### Address space for bit-string instructions

| Device | Memory space address | Operation |
|---|---|---|
| HuC6261 | A0000000 - A3FFFFFF | Read |
| | B0000000 - B3FFFFFF | Write |
| HuC6270 #0 | A4000000 - A7FFFFFF | Read |
| | B4000000 - B7FFFFFF | Write |
| HuC6270 #1 | A8000000 - ABFFFFFF | Read |
| | B8000000 - BBFFFFFF | Write |
| HuC6272 | AC000000 - AFFFFFFF | Read |
| | BC000000 - BFFFFFFF | Write |

# Chapter 2: Timer control unit (TMC)

**Structure**

1. Timer interrupt control circuit
2. Full count of the timer counter
3. Read accuracy of the timer counter
4. Timer counter clock
5. Interrupt period

**Functions**

### 1. Timer interrupt control circuit

- It consists of the timer control status register (TCR), the timer register (TMR) and the timer counter (DWC).
- The timer control status register has a bit each for timer count enable, interrupt enable and interrupt request.
- The timer register and timer counter are 16 bits wide.
- The timer counter is a down counter.
- The count clock is 1/30 of the system clock (43 MHz).
- The CPU can read and write the timer control status register and the timer register. It can read the timer counter, also while it is counting.
- When the timer counter borrows as a result of the decrement, it sets the interrupt request bit and, if interrupts are enabled, reports a timer interrupt.
- After a borrow the counter loads the value of the timer register and goes on counting.
- Writing "1" to the timer count enable, interrupt enable and interrupt request bits of the timer control status register also generates a timer interrupt.
- Write "0" to the interrupt request bit to reset the timer interrupt.
- For a full 16-bit count, software writes "FFFFH" to the timer register. Writing "0000H" is prohibited because it causes an immediate borrow.

### 2. Full count of the timer counter

Count = 2^16 - 1 = 65535 counts. This applies only when software has written "FFFF" to the timer register for a full 16-bit count, and when "FFFF" is auto-preloaded.

### 3. Read accuracy of the timer counter

-1 count, +0 counts (never off in the +1 direction).

### 4. Timer counter clock

- Clock frequency = 42.95454 x 1/30 = 1.431818 MHz
- Clock period = 1/1.431818 = 698.4128 ns

### 5. Interrupt period

Period = clock period x count = 45.77048 ms

## 2.1 Timer control unit, details (TMC)

**Structure**

1. Timer control status register (TCR)
2. Timer register (TMR)
3. Timer counter (DWC: 16-bit down counter)

**Functions**

### 1. Timer control status register (TCR)

Register that controls the timer (only 3 bits are valid).

Address: 0000 0F00H (I/O) (R/W), 8000 0F00H (I/O, memory) (R/W)

| Bit | 15-3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|
| Field | Reserved | TIREQ | TCE | TIEN |

Initial values: TIREQ = 0, TCE = 0, TIEN = 0.

- **TIREQ (timer interrupt request):** set when the timer counter borrows. Write "0" to it to release the timer interrupt. As a forced timer interrupt request, setting it to "1" together with TCE and TIEN outputs the timer interrupt signal (XINTTM).
- **TCE (timer count enable):** "1" runs the timer counter, "0" stops it.
- **TIEN (timer interrupt enable):** when this bit is "1" and TCE and TIREQ become "1", the timer interrupt signal (XINTTM) is output. When it is "0", the timer interrupt is suppressed even if TCE and TIREQ are "1".

### 2. Timer register (TMR)

16-bit register that sets the initial value of the timer counter. Writing "0" is prohibited.

Address: 0000 0F80H (I/O) (R/W), 8000 0F80H (I/O, memory) (R/W)

| Bit | 15-0 |
|---|:-:|
| Field | B15-B0 |

Initial value: all bits 1.

### 3. Timer counter (DWC: 16-bit down counter)

- 16-bit down counter.
- Its initial value is loaded from the timer register (TMR).
- When the countdown borrows, the counter (DWC) loads the value of the timer register (TMR) and goes on counting.

Address: 0000 0FC0H (I/O) (R), 8000 0FC0H (I/O, memory) (R)

| Bit | 15-0 |
|---|:-:|
| Field | B15-B0 |

Initial value: all bits 1.

# Chapter 3: Interrupt control unit (ITC)

**Structure**

1. Interrupt control circuit

**Functions**

### 1. Interrupt control circuit

- Outputs the interrupts from the peripheral IC chips and from the timer in the G/A as one interrupt request signal, together with signals that give the interrupt level with the highest priority at that time.
- The interrupt level can be set for every interrupt source.
- Every interrupt source can be disabled or enabled.
- The NMI source caused by a CPU address error, and the interrupt sources, are recorded in a status register that the CPU can read. An address error is detected by the CPU (V810): the address calculated by a load/store or I/O instruction was not aligned and the CPU forced the alignment.

### Interrupt types and initial interrupt levels

| Interrupt signal | Output to /INTV3 - /INTV0 | Interrupt source | Remarks |
|---|:-:|---|---|
| NMI | - | Address error (and debugger) | XAERR |
| INTF (highest) | 0000 | HuC6273 | XINT73 |
| INTE | 0001 | HuC6270 #1 | XINT7B |
| INTD | 0010 | HuC6272 | XINT72 |
| INTC | 0011 | HuC6270 #0 | XINT7A |
| INTB | 0100 | K port | XINTKP |
| INTA | 0101 | EXT (spare) | XINTEX |
| INT9 | 0110 | Timer | XINTTM |
| INT8 | 0111 | - | - |
| INT7 - 0 (lowest) | 1XXX | Not usable | /INTV3 is used at 0 |

## 3.1 Interrupt control unit, details (ITC)

**Structure**

1. Interrupt signal status register (ISR)
2. Address error status clear controller (AESCC)
3. Interrupt mask register (IMR)
4. Interrupt level setting registers (ILR0, ILR1)

**Functions**

### 1. Interrupt signal status register (ISR)

Register that shows the request state of each interrupt signal.

Address: 0000 0E00H and 8000 0E00H (read)

| Bit | 15-8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | - | AERR | INTTM | INTEX | INTKP | INT7A | INT72 | INT7B | INT73 |

The sources are, from D7: address error, timer, EXT, K port, 6270#0, 6272, 6270#1, 6273. Initial value: D7 to D0 all 0.

- 1: interrupt requested
- 0: no interrupt requested

Reading this address outputs the state of each interrupt, and of the NMI from an address error, on D7-0, whatever the setting of the mask register (IMR).

Interrupts other than NMI are not latched, because each source holds its interrupt request signal until the CPU does what is needed to release it.

The address error status, the source of the NMI, is held after a single address error until the address error status clear controller clears it.

### 2. Address error status clear controller (AESCC)

Clears the address error status.

Address: 0000 0E00H and 8000 0E00H (write)

Writing to this address clears the address error status.

### 3. Interrupt mask register (IMR)

Register that disables and enables every interrupt source.

Address: 0000 0E40H and 8000 0E40H (read / write)

| Bit | 15-7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | - | INTTM | INTEX | INTKP | INT7A | INT72 | INT7B | INT73 |

Initial value: D6 to D0 all 1.

- 1: interrupt disabled
- 0: interrupt enabled

Writing to this address disables and enables every interrupt source. Reading it outputs the setting of each on D6-0.

### 4. Interrupt level setting registers (ILR0, ILR1)

Registers that set the interrupt level of each interrupt source.

**ILR0**

Address: 0000 0E80H and 8000 0E80H (read / write)

| Bit | 15-12 | 11-9 | 8-6 | 5-3 | 2-0 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | - | INT7A (6270#0) level | INT72 (6272) level | INT7B (6270#1) level | INT73 (6273) level |
| Initial value | - | 100 | 101 | 110 | 111 |

**ILR1**

Address: 0000 0EC0H and 8000 0EC0H (read / write)

| Bit | 15-9 | 8-6 | 5-3 | 2-0 |
|---|:-:|:-:|:-:|:-:|
| Field | - | INTTM (timer) level | INTEX (EXT) level | INTKP (K port) level |
| Initial value | - | 101 | 110 | 111 |

> **[Translator]** These ILR1 initial values contradict the table of initial levels at the start of this chapter (INTKP = INTB = 011, INTEX = INTA = 010, INTTM = INT9 = 001). The PC-FXGA board manual (`FXGABOAD`, 2.7) also gives 3, 2 and 1. Set the levels explicitly rather than relying on the initial values.

Writing to these addresses sets the interrupt levels of every interrupt source. The levels can only be changed while all interrupts are masked in the interrupt mask register (IMR).

Reading them outputs the level settings on D11-0 or D8-0, whatever the setting of the mask register (IMR).

If the same interrupt level is set for different interrupt sources, software has to allow for that and sort it out in the interrupt handler routine.

Values used for the interrupt level setting:

| Interrupt level | INTF | INTE | INTD | INTC | INTB | INTA | INT9 | INT8 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Value | 111 | 110 | 101 | 100 | 011 | 010 | 001 | 000 |

# Chapter 4: Expansion bus access control unit (EBC)

**Structure**

1. Address decoder
2. WAIT control unit

**Functions**

### 1. Address decoder

Decodes the address output by the CPU and outputs a select signal when it is in the address area opened to the expansion bus.

Address: 00400000 to 00800000 (I/O), 80400000 to 80800000 (I/O, MEM)

In the product, the addresses output on the bus are defined by the product specification.

### 2. WAIT control unit

Access to the expansion bus is basically a 4-clock (2 WAIT) cycle; 2 WAITs are inserted automatically. The WAIT cycle can be extended by inputting an L level to the XEB pin.

# Chapter 5: K port control unit (KPC)

**Structure**

1. K port 0 control (K0CR)
2. K port 0 status (K0SR)
3. K port 0 data low (K0DL)
4. K port 0 data high (K0DH)
5. K port 1 control (K1CR)
6. K port 1 status (K1SR)
7. K port 1 data low (K1DL)
8. K port 1 data high (K1DH)

**Functions**

### 1. K port 0 control (K0CR)

Register that controls the data transfer of K port 0.

Address: 0000 0000H and 8000 0000H (write)

| Bit | 15-3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|
| Field | - | K0IOS | K0MOD | K0TRG |

Initial values: K0IOS = 1, K0MOD = 1, K0TRG = 0.

- **D2 (K0IOS), K port 0 input/output setting**
  - 1: input (initial value)
  - 0: output
- **D1 (K0MOD), K port 0 mode setting**
  - 1: mode with multitap clear (initial value). Use it for the first data transfer when a multitap is connected.
  - 0: mode without multitap clear. Use it for the second and later data transfers when a multitap is connected.
- **D0 (K0TRG), K port 0 transfer start**
  - 1: starts the K port 0 transfer sequence according to the input/output and mode settings. It is rewritten to 0 when the 32-bit transfer has ended.
  - 0: does not start the K port 0 transfer sequence. Only the system can write this, so software cannot write 0. (Initial value)

It can only be written while K0TRG = 0 and K0END = 0 in K0SR during the K0CR write cycle.

Control by K0CR register value:

| Value | K0IOS | K0MOD | K0TRG | Control |
|:-:|:-:|:-:|:-:|---|
| 0 | 0 | 0 | 0 | Output, no multitap clear |
| 1 | 0 | 0 | 1 | Output, no multitap clear, start transfer |
| 2 | 0 | 1 | 0 | Output, multitap clear |
| 3 | 0 | 1 | 1 | Output, multitap clear, start transfer |
| 4 | 1 | 0 | 0 | Input, no multitap clear |
| 5 | 1 | 0 | 1 | Input, no multitap clear, start transfer |
| 6 | 1 | 1 | 0 | Input, multitap clear |
| 7 | 1 | 1 | 1 | Input, multitap clear, start transfer |

### 2. K port 0 status (K0SR)

Register that shows the state of the data transfer of K port 0.

Address: 0000 0000H and 8000 0000H (read)

| Bit | 15-4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | - | K0END | K0IOS | K0MOD | K0TRG |

Initial values: K0END = 0, K0IOS = 1, K0MOD = 1, K0TRG = 0.

- **D3 (K0END), K port 0 transfer end state**
  - 1: set to 1 when the K port 0 transfer sequence ends. An interrupt is generated if the K port interrupt is not masked.
  - 0: cleared when either the upper or lower halfword of the K port 0 data register is read or written.
- **D2 (K0IOS), K port 0 input/output setting state**
  - 1: set to input
  - 0: set to output
- **D1 (K0MOD), K port 0 mode setting state**
  - 1: mode with multitap clear
  - 0: mode without multitap clear
- **D0 (K0TRG), K port 0 transfer state**
  - 1: the K port 0 transfer sequence has started, according to the input/output and mode settings. It is rewritten to 0 when the 32-bit transfer has ended.
  - 0: the K port 0 transfer sequence has not started.

If K0END changes from 0 to 1 or K0TRG changes from 1 to 0 at the rising edge of the clock after the T2 state of a K0SR read cycle, the data read is undefined.

State by K0SR register value:

| Value | K0END | K0IOS | K0MOD | K0TRG | State |
|:-:|:-:|:-:|:-:|:-:|---|
| 0 | 0 | 0 | 0 | 0 | Output, no multitap clear, not transferring |
| 1 | 0 | 0 | 0 | 1 | Output, no multitap clear, transferring |
| 2 | 0 | 0 | 1 | 0 | Output, multitap clear, not transferring |
| 3 | 0 | 0 | 1 | 1 | Output, multitap clear, transferring |
| 4 | 0 | 1 | 0 | 0 | Input, no multitap clear, not transferring |
| 5 | 0 | 1 | 0 | 1 | Input, no multitap clear, transferring |
| 6 | 0 | 1 | 1 | 0 | Input, multitap clear, not transferring |
| 7 | 0 | 1 | 1 | 1 | Input, multitap clear, transferring |
| 8 | 1 | 0 | 0 | 0 | Output, no multitap clear, transfer completed |
| 9 | 1 | 0 | 0 | 1 | - |
| A | 1 | 0 | 1 | 0 | Output, multitap clear, transfer completed |
| B | 1 | 0 | 1 | 1 | - |
| C | 1 | 1 | 0 | 0 | Input, no multitap clear, transfer completed |
| D | 1 | 1 | 0 | 1 | - |
| E | 1 | 1 | 1 | 0 | Input, multitap clear, transfer completed |
| F | 1 | 1 | 1 | 1 | - |

### 3. K port 0 data low (K0DL)

K port 0 input/output data register (lower halfword).

Address: 0000 0040H and 8000 0040H (read / write)

| Bit | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | K0SD15 | K0SD14 | K0SD13 | K0SD12 | K0SD11 | K0SD10 | K0SD9 | K0SD8 | K0SD7 | K0SD6 | K0SD5 | K0SD4 | K0SD3 | K0SD2 | K0SD1 | K0SD0 |

Initial value: all bits 0.

- 1: "L" input/output data on the corresponding K0SD
- 0: "H" input/output data on the corresponding K0SD

Reading or writing this address clears K0END in K0SR. It can only be read or written while K0TRG = 0 in K0SR during the K0DL read / write cycle.

### 4. K port 0 data high (K0DH)

K port 0 input/output data register (upper halfword).

Address: 0000 0042H and 8000 0042H (read / write)

| Bit | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | K0SD31 | K0SD30 | K0SD29 | K0SD28 | K0SD27 | K0SD26 | K0SD25 | K0SD24 | K0SD23 | K0SD22 | K0SD21 | K0SD20 | K0SD19 | K0SD18 | K0SD17 | K0SD16 |

Initial value: all bits 0.

- 1: "L" input/output data on the corresponding K0SD
- 0: "H" input/output data on the corresponding K0SD

Reading or writing this address clears K0END in K0SR. It can only be read or written while K0TRG = 0 in K0SR during the K0DH read / write cycle.


### 5. K port 1 control (K1CR)

Register that controls the data transfer of K port 1.

Address: 0000 0080H and 8000 0080H (write)

| Bit | 15-3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|
| Field | - | K1IOS | K1MOD | K1TRG |

Initial values: K1IOS = 1, K1MOD = 1, K1TRG = 0.

- **D2 (K1IOS), K port 1 input/output setting**
  - 1: input (initial value)
  - 0: output
- **D1 (K1MOD), K port 1 mode setting**
  - 1: mode with multitap clear (initial value). Use it for the first data transfer when a multitap is connected.
  - 0: mode without multitap clear. Use it for the second and later data transfers when a multitap is connected.
- **D0 (K1TRG), K port 1 transfer start**
  - 1: starts the K port 1 transfer sequence according to the input/output and mode settings. It is rewritten to 0 when the 32-bit transfer has ended.
  - 0: does not start the K port 1 transfer sequence. Only the system can write this, so software cannot write 0. (Initial value)

It can only be written while K1TRG = 0 and K1END = 0 in K1SR during the K1CR write cycle.

Control by K1CR register value:

| Value | K1IOS | K1MOD | K1TRG | Control |
|:-:|:-:|:-:|:-:|---|
| 0 | 0 | 0 | 0 | Output, no multitap clear |
| 1 | 0 | 0 | 1 | Output, no multitap clear, start transfer |
| 2 | 0 | 1 | 0 | Output, multitap clear |
| 3 | 0 | 1 | 1 | Output, multitap clear, start transfer |
| 4 | 1 | 0 | 0 | Input, no multitap clear |
| 5 | 1 | 0 | 1 | Input, no multitap clear, start transfer |
| 6 | 1 | 1 | 0 | Input, multitap clear |
| 7 | 1 | 1 | 1 | Input, multitap clear, start transfer |

### 6. K port 1 status (K1SR)

Register that shows the state of the data transfer of K port 1.

Address: 0000 0080H and 8000 0080H (read)

| Bit | 15-4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|
| Field | - | K1END | K1IOS | K1MOD | K1TRG |

Initial values: K1END = 0, K1IOS = 1, K1MOD = 1, K1TRG = 0.

- **D3 (K1END), K port 1 transfer end state**
  - 1: set to 1 when the K port 1 transfer sequence ends. An interrupt is generated if the K port interrupt is not masked.
  - 0: cleared when either the upper or lower halfword of the K port 1 data register is read or written.
- **D2 (K1IOS), K port 1 input/output setting state**
  - 1: set to input
  - 0: set to output
- **D1 (K1MOD), K port 1 mode setting state**
  - 1: mode with multitap clear
  - 0: mode without multitap clear
- **D0 (K1TRG), K port 1 transfer state**
  - 1: the K port 1 transfer sequence has started, according to the input/output and mode settings. It is rewritten to 0 when the 32-bit transfer has ended.
  - 0: the K port 1 transfer sequence has not started.

If K1END changes from 0 to 1 or K1TRG changes from 1 to 0 at the rising edge of the clock after the T2 state of a K1SR read cycle, the data read is undefined.

State by K1SR register value:

| Value | K1END | K1IOS | K1MOD | K1TRG | State |
|:-:|:-:|:-:|:-:|:-:|---|
| 0 | 0 | 0 | 0 | 0 | Output, no multitap clear, not transferring |
| 1 | 0 | 0 | 0 | 1 | Output, no multitap clear, transferring |
| 2 | 0 | 0 | 1 | 0 | Output, multitap clear, not transferring |
| 3 | 0 | 0 | 1 | 1 | Output, multitap clear, transferring |
| 4 | 0 | 1 | 0 | 0 | Input, no multitap clear, not transferring |
| 5 | 0 | 1 | 0 | 1 | Input, no multitap clear, transferring |
| 6 | 0 | 1 | 1 | 0 | Input, multitap clear, not transferring |
| 7 | 0 | 1 | 1 | 1 | Input, multitap clear, transferring |
| 8 | 1 | 0 | 0 | 0 | Output, no multitap clear, transfer completed |
| 9 | 1 | 0 | 0 | 1 | - |
| A | 1 | 0 | 1 | 0 | Output, multitap clear, transfer completed |
| B | 1 | 0 | 1 | 1 | - |
| C | 1 | 1 | 0 | 0 | Input, no multitap clear, transfer completed |
| D | 1 | 1 | 0 | 1 | - |
| E | 1 | 1 | 1 | 0 | Input, multitap clear, transfer completed |
| F | 1 | 1 | 1 | 1 | - |

### 7. K port 1 data low (K1DL)

K port 1 input/output data register (lower halfword).

Address: 0000 00C0H and 8000 00C0H (read / write)

| Bit | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | K1SD15 | K1SD14 | K1SD13 | K1SD12 | K1SD11 | K1SD10 | K1SD9 | K1SD8 | K1SD7 | K1SD6 | K1SD5 | K1SD4 | K1SD3 | K1SD2 | K1SD1 | K1SD0 |

Initial value: all bits 0.

- 1: "L" input/output data on the corresponding K1SD
- 0: "H" input/output data on the corresponding K1SD

Reading or writing this address clears K1END in K1SR. It can only be read or written while K1TRG = 0 in K1SR during the K1DL read / write cycle.

### 8. K port 1 data high (K1DH)

K port 1 input/output data register (upper halfword).

Address: 0000 00C2H and 8000 00C2H (read / write)

| Bit | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Field | K1SD31 | K1SD30 | K1SD29 | K1SD28 | K1SD27 | K1SD26 | K1SD25 | K1SD24 | K1SD23 | K1SD22 | K1SD21 | K1SD20 | K1SD19 | K1SD18 | K1SD17 | K1SD16 |

Initial value: all bits 0.

- 1: "L" input/output data on the corresponding K1SD
- 0: "H" input/output data on the corresponding K1SD

Reading or writing this address clears K1END in K1SR. It can only be read or written while K1TRG = 0 in K1SR during the K1DH read / write cycle.


# Address list (memory map)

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

# I/O access space, details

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

# Internal registers

| Block | Register | Signal | Address (I/O) | Address (I/O, MEM) |
|---|---|---|---|---|
| TMC | TCR | XTCR | 0000 0F00 | 8000 0F00 |
| TMC | TMR | XTMR | 0000 0F80 | 8000 0F80 |
| TMC | DWC | XDCR | 0000 0FC0 | 8000 0FC0 |
| KPC | K0CR (K0SR) | XK0CR | 0000 0000 | 8000 0000 |
| KPC | K0DL | XK0DL | 0000 0040 | 8000 0040 |
| KPC | K0DH | XK0DH | 0000 0042 | 8000 0042 |
| KPC | K1CR (K1SR) | XK1CR | 0000 0080 | 8000 0080 |
| KPC | K1DL | XK1DL | 0000 00C0 | 8000 00C0 |
| KPC | K1DH | XK1DH | 0000 00C2 | 8000 00C2 |
| IOC | VER | XVER | 0000 0CC0 | 8000 0CC0 |
| ITC | ISR | XISR | 0000 0E00 | 8000 0E00 |
| ITC | IMR | XIMR | 0000 0E40 | 8000 0E40 |
| ITC | ILR0 | XILR0 | 0000 0E80 | 8000 0E80 |
| ITC | ILR1 | XILR1 | 0000 0EC0 | 8000 0EC0 |

# Copyright and registered trademarks

- This technical document is part of the software development tools for the PC-FXGA. Do not use it for any purpose other than developing software for the PC-FX and PC-FXGA.
- Hudson Soft Co., Ltd. accepts no responsibility or liability for any damage, direct or indirect, resulting from the use of this technical document.
- Hudson Soft Co., Ltd. does not answer questions directly about the contents of this technical document or anything else. Please refrain from making inquiries.
- Before using this technical document, please read the "Software Terms of Use" carefully.
- The copyright of this technical document is held by Hudson Soft Co., Ltd.

(C)1995 HUDSON SOFT
