# iPod classic 6G/7G → FSC-BT1036C: I2S tap wiring guide

Board: "FSC-BT1036C I2S", Gerber rev 2026-11-02 ([Gerbers](gerber/Gerber_FSC-BT1036C_I2S_2026-11-02.zip)) · iPod logic board 820-2168. The analog alternative, the Line-Out board, is in [section 5](#5-the-line-out-board-analog-input).

PDF edition: [WIRING.pdf](WIRING.pdf)

The iPod's CPU sends its audio to the DAC (U23, CS42L55) as an I2S stream; the DAC drives the clocks, with BCLK at about 12 MHz. This mod taps that stream with three wires, shifts it from 1.8 V to 3.3 V, and feeds it to a Bluetooth module set up as an I2S slave and A2DP source. Five more wires bring power, ground and the control UART.

| iPod logic board (front + back) | Wires | I2S Bluetooth board |
|---|---|---|
| U23 DAC · CS42L55, I2S at 1.8 V logic | WS · DI · BCLK | Level shifter SN74AXC4T774 · 1.8 → 3.3 V |
| PMU rails | 1.8 V · 3.3 V · GND | Supply pads |
| Dock UART pads (back), 3.3 V logic | TX · RX | FSC-BT1036C · I2S slave · A2DP source |

## The eight wires

| # | PCB pad | iPod tap point | What it carries |
|---|---------|----------------|-----------------|
| 1 | WS   | U23 pin 2 (LRCK) | I2S word clock, iPod → module |
| 2 | DI   | U23 pin 1 (SDIN) | I2S audio data, iPod → module |
| 3 | BCLK | U23 pin 36 (SCLK) | I2S bit clock, iPod → module |
| 4 | 1.8V | pad on the right-hand 1.8 V cap (B) | shifter reference supply (VCCA) |
| 5 | 3.3V | left end of the small cap by the PMU (C) | module + shifter VCCB supply |
| 6 | GND  | right end of that cap (D) | common ground |
| 7 | TX   | UART pad on dock pin 13, back (upper) | module TX → iPod RX |
| 8 | RX   | UART pad on dock pin 12, back (lower) | iPod TX → module RX |

**Before you start.** Disconnect the battery. The shifter's iPod side is 1.8 V, so never put 3.3 V on a U23 pin. If the UART stays silent, swap TX and RX: both sides are 3.3 V.

## 1. The DAC: U23 (CS42L55)

![U23 pinout](images/dac_u23_pinout.png)

Redrawn from the CS42L55 pin list in the datasheet orientation: chip text upright, pin-1 dot at the top left, pins counted counter-clockwise. On the iPod board the chip sits rotated 180° relative to this drawing, so the pin-1 dot is at the **bottom right** of the package and the pin order runs the other way round (photo below).

![U23 photo with pins 1, 2, 36 marked](images/u23_photo_annotated.jpg)

U23 on the board, rotated 180° from the drawing above. The marker positions are estimated from the photo.

Finding the pins on the real chip:

1. Find the pin-1 dimple: bottom-right corner of the package in the photo.
2. Pin 1 (SDIN → DI) is the bottom pad of the **right** edge, pin 2 (LRCK → WS) the one above it.
3. Pin 36 (SCLK → BCLK) is the pad on the **bottom** edge next to that corner.
4. Solder to the pad where its trace leaves the chip, or to the nearest via, rather than to the pin itself. The pins are about 0.4 mm apart and 0.1 mm wire will not forgive a bridge.

An example of a finished tap. The board is turned about 180° from the photos above and in section 2 (C194 and the C120/C121/C200/C202 row are on U23's left here), so the pin-1 corner is at the top left.

![U23 tap example](images/dac_u23_tap_example.jpg)

## 2. Front board: DAC and power points

Component side of the logic board (820-2168):

![Front board with A–D marked](images/front_annotated.jpg)

![B: 1.8 V pad](images/front_inset_1v8.jpg) ![C: 3.3 V pad, D: GND pad](images/front_inset_3v3_gnd.jpg)

| Point | Location | Wire to PCB pad | Check before soldering |
|-------|----------|-----------------|------------------------|
| A | U23 DAC (CS42L55) | WS, DI, BCLK | pins 2, 1, 36 (section 1); pin-1 dimple bottom right |
| B | Top terminal of the right-most cap of the three in a row, right of the PMU | 1.8V | Reads 1.8 V when the iPod is on; same net as U23 VL (pin 33) |
| C | Left end of the small cap above the "L14" marking, just below the PMU | 3.3V | Reads 3.3 V only after the iPod has booted |
| D | Right end of the same small cap | GND | Beeps to any shield or screw post |

The boxed A and B printed on the board are Apple's silkscreen, not these points. Confirm B, C and D with a multimeter before soldering: 1.8 V at B, 3.3 V at C once the iPod has booted, and D beeping to ground (C and D swap if the cap is mounted the other way round).

## 3. Back board: UART pads

Button side of the logic board:

![Back board with UART pads marked](images/back_annotated.jpg)

![UART pads close-up](images/uart_closeup_annotated.jpg)

| Pad (photo) | Dock pin | Role (iPod side) | PCB pad |
|-------------|----------|------------------|---------|
| lower | 12 | iPod TX (iPod → accessory) | **RX** (module RX) |
| upper | 13 | iPod RX (accessory → iPod) | **TX** (module TX) |

Identify the pads (iPod off, battery disconnected):

1. On the 30-pin dock connector J1, find pins 1 and 2: they beep to GND. Count along to pins 12 (the iPod's serial TxD) and 13 (its RxD).
2. Probe each circled pad against pin 12 and pin 13. The pad that beeps to pin 12 is the iPod's TX and goes to the PCB pad **RX**; the pad on pin 13 is the iPod's RX and goes to **TX**.
3. If a pad beeps to neither, it is not the dock UART: re-photograph that area before soldering.

## 4. The Bluetooth board: pad map and bring-up

![I2S board, top and bottom](images/board_i2s.jpg)

"iPod BT v1.0 I2S", top and bottom, 21.4 × 42.6 mm, two layers. Fabrication files: [Gerber_FSC-BT1036C_I2S_2026-11-02.zip](gerber/Gerber_FSC-BT1036C_I2S_2026-11-02.zip) (EasyEDA Pro export: copper, mask, paste, silkscreen, outline, drills, flying-probe netlist).

| Part | Footprint | Value | Connection |
|------|-----------|-------|------------|
| FSC-BT1036C | module | | UART_TX pin 13, UART_RX pin 14, I2S BCLK / DI / WS pins 4 / 5 / 7, VDD pin 33 |
| SN74AXC4T774 | WQFN-16 (BQB) | | VCCA 1.8 V, VCCB 3.3 V; DIR1–4 at VCCA (A → B), OE̅ and the unused A4 to GND, B4 open |
| C1 | 0402 | | 1.8 V (VCCA) bypass; TI recommends 0.1 µF |
| C2, C3 | 0402 | | 3.3 V bypass |
| R7 | 0402 | 4.7 kΩ | in series with the module TX, so a dock accessory's TX wins the shared iPod RX line |
| R5, R6 | 0402 | not fitted | would pull the module's NC pins 34 / 36 to 3.3 V |

Checked against the netlist: the pad printed RX goes straight to the module's UART_RX, the one printed TX through R7 to its UART_TX; the pads printed WS, DI and BCLK reach the module's I2S_WS, I2S_DI and I2S_BCLK through shifter channels 1, 2 and 3.

Pad map, drawn from the Gerber files (top copper and silkscreen), lower part of the board:

![PCB pad map](images/pcb_pad_map.png)

Pad numbers match the wire table. Grey rings are 0.3 mm vias. Silkscreen is shown as on the board.

### Soldering order

Use 0.1 mm enamelled wire. Tin each end first with flux at about 350–380 °C so the enamel burns off, then tack it to the pad with a quick touch. Keep the I2S wires (1–3) under about 5 cm and the rest under about 10 cm; put a dab of glue or tape a few millimetres from every joint as strain relief.

1. GND (6) · 2. 3.3 V (5) and 1.8 V (4) · 3. WS, DI, BCLK (1–3) · 4. TX, RX (7, 8)

### Check, then bring up

1. **Continuity** (iPod off, battery out): every tap point to its PCB pad; no beeps between neighbouring pads; GND to iPod ground.
2. **Rails:** boot the iPod. 1.8 V appears early; the 3.3 V cap only mid-boot, so wait for the menu before judging pad 5.
3. **Audio:** pair a Bluetooth headphone and play a track. Silence or noise points to a wrong or shorted I2S wire (WS, DI, BCLK): re-check those three.

Not wired on this board: module RESET (module pin 8, P15) and MCLK; R5 and R6 would pull the module's NC pins 34 and 36 up to 3.3 V and stay unfitted until their purpose is confirmed.

## 5. The Line-Out board (analog input)

![Line-Out board, top and bottom](images/board_lineout.jpg)

"iPod BT v1.0 Line-Out", 21.4 × 41.5 mm, two layers: [Gerber_FSC-BT1036C_Line-Out_2026-11-02.zip](gerber/Gerber_FSC-BT1036C_Line-Out_2026-11-02.zip). Instead of tapping the DAC, it feeds the iPod's analog line out into the module's line input (MIC0), so there is no shifter and no 1.8 V wire. Select it on the iPod with Settings › Bluetooth › Settings › Audio Source › Line Out (`AT+I2SCFG=0`; Digital is the I2S board). **Not yet tried on a device** (line-out input test).

| Pad | iPod side | On the board |
|-----|-----------|--------------|
| LINE_L | dock pin 4, line out L | R2, then R4 and C7 to GND, then C5 to MIC0_LP (pin 43) |
| LINE_R | dock pin 3, line out R | R1, then R3 and C6 to GND, then C4 to MIC0_RP (pin 40) |
| LINE_GND | dock pin 2, audio ground | MIC0_LN and MIC0_RN (pins 44, 41) |
| 3.3V, GND, RX, TX | as wires 5–8 above | as on the I2S board, R7 in series with the module TX |

Some dock pinouts swap line-out pins 3 and 4; swapping them only exchanges left and right. R1/R3 and R2/R4 divide the line out down to the module's input level: the line out gives about 1 Vrms and the module's input takes typically 200 mVrms, so roughly −14 dB. C6/C7 filter and C4/C5 AC-couple. The resistor and capacitor values aren't in the Gerbers.

## Photo credits

The board photos (`front_annotated.jpg`, `front_inset_1v8.jpg`, `front_inset_3v3_gnd.jpg`, `u23_photo_annotated.jpg`, `back_annotated.jpg`, `uart_closeup_annotated.jpg`) are cropped from two photos of the same 820-2168 board, with markers added:

- [IPod classic 80 GB (A1238, YMV) - board-0020.jpg](https://commons.wikimedia.org/wiki/File:IPod_classic_80_GB_%28A1238,_YMV%29_-_board-0020.jpg) (component side)
- [IPod classic 80 GB (A1238, YMV) - board-0021.jpg](https://commons.wikimedia.org/wiki/File:IPod_classic_80_GB_%28A1238,_YMV%29_-_board-0021.jpg) (button side)

© Raimond Spekking / [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) (via Wikimedia Commons). The adapted images are under the same licence.

`dac_u23_tap_example.jpg` is this project's own photo. The U23 pinout and the pad map are drawings made for this guide; `board_i2s.jpg`, `board_lineout.jpg` and `boards_top.jpg` are renders of this project's Gerbers.
