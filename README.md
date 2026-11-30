# Dice Shaker for M5Stack Cardputer

## Summary 

A pocket dice roller for the [M5Stack Cardputer](https://docs.m5stack.com/en/core/Cardputer). Should be useful for any of those times when you need to role dice. Like any RPG? Even important life decisions?


![](./pics/IMG_0949.jpeg)
![](./pics/IMG_0951.jpeg)
![](./pics/IMG_0952.jpeg)



## Deets

- Dice: d4, d6, d8, d10, d12, d20, d100 — throw 1 to 9 at once
- True hardware randomness from the ESP32 RNG (`esp_random()`), without modulo bias
- Tumble animation that eases to a stop, with a dice-rattle sound
- d6 shows pips; other dice show numbers on a shape for that die
  (triangle d4, diamond d8, pentagon d10/d12, hexagon d20, near-round 17-sided d100)
- Sort the rolled dice into ascending order with `s`; press again to go back to the order they were rolled in
- Max rolls get a green rim, natural 1s get a red rim
- Header shows the total; each roll is also logged to the serial monitor
- Shake to roll on units with an IMU (Cardputer ADV); the header shows `SHAKE` when one is found
- Drawn to an off-screen sprite (`M5Canvas`) so nothing flickers

## Key map

| Key | Action |
| --- | --- |
| `Enter` or `Space` | Roll |
| `,` / `/` (left / right arrows) | Previous / next die type |
| `;` / `.` (up / down arrows) | One more / one fewer die |
| `1`–`9` | Set the number of dice |
| `q` `w` `e` `r` `t` `y` `u` | Pick d4, d6, d8, d10, d12, d20 or d100 |
| `s` (after a roll) | Sort dice ascending / back to roll order |
| `m` | Mute / unmute |
| Shake (ADV only) | Roll |


## Build and flash

You need [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html)
(or the PlatformIO extension for VS Code).

```powershell
pio run
```

To flash it, connect the Cardputer over USB-C and run:

```powershell
pio run -t upload
```

If the upload can't find the device, put the Cardputer into download mode: hold
**G0** (the button on top) while you plug in USB or press reset, then run the upload again.
Press reset afterwards to start the app.

To watch the roll log over serial:

```powershell
pio device monitor
```

## Project layout

- `platformio.ini`: board `m5stack-stamps3` with the `M5Cardputer` and `M5Unified` libraries
- `src/main.cpp`: the whole app (die table, RNG, drawing, input, sound, shake detection)

To change the dice colours or shortcuts, edit the `DICE[]` table at the top of `main.cpp`.
The shake sensitivity is set in `handleShake()`.
