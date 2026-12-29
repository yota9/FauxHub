# FauxHub

A compact homemade station for the iFixit FixHub smart soldering iron, built around an ESP32-S3 Super Mini. Plug in a USB-C PD supply and the iron, then watch the tip temperature on a small OLED and change it with a knob.

![The station in its printed case](img/case.png)

The iron keeps doing the heating by itself. The station only passes power through, reads the iron's state over USB, and writes a new working temperature when you turn the knob.

> This is an unofficial hobby project. It is not affiliated with or endorsed by iFixit.
>
> It was made with vibe coding: the firmware, the case and this README were created with the help of an AI assistant, and the station was assembled and tried out on real hardware.
>
> Build and use it at your own risk. The author takes no responsibility for any damage, injury or loss.

## Features

- Live tip temperature, iron state, heater power and supply voltage
- The setpoint replaces power and voltage while the tip is far from it
- Setpoint from 200 to 420 °C in steps of 1, 5 or 10 °C
- Settings menu for the iron's idle, sleep and temperature offset
- Each change is read back from the iron, and `REJECTED` is shown if the iron did not accept it
- Shows °C or °F, whichever unit the iron itself is set to
- Live readings on the station's web page
- Firmware updates from a web browser over Wi-Fi, with automatic return to the old version
- 3D-printed case with a tilted front

## Real-life photos

The photos show an earlier version of the case, so small details differ from the current files in `stl/`.

![The working station with the iron hanging on its side](img/photo_case.jpg)

![The same station with the lid off](img/photo_inside.jpg)

## Using it

| Main screen | Wi-Fi screen |
|---|---|
| ![Main screen with temperature, power, voltage and state](img/display_main.png) | ![Wi-Fi screen with address and code](img/display_wifi.png) |
| **Settings menu** | **Changing a setting** |
| ![Settings menu](img/display_menu.png) | ![Changing the idle temperature](img/display_edit.png) |

| Action | Result |
|---|---|
| Turn the knob | Changes the setpoint. It is sent 0.6 s after the last click |
| Press the knob | Switches between the main and Wi-Fi screens |
| Hold the knob for about a second | Opens the settings menu. Inside it, goes back without saving |

| Message on the display | Meaning |
|---|---|
| `NO IRON` | Nothing is connected to the iron socket |
| `NO TIP` | The iron reports that no tip is installed |
| `NO REPLY` | The iron is connected but does not answer |
| `WRONG DEVICE` | A different USB device is connected |
| `PC MODE` | A computer was found at startup, so the board is ready to flash |

If the onboard LED blinks red, the display was not found on the I2C bus.

### Settings menu

Turn the knob to choose an item and press to open it. Turn to change the value and press again to save. Hold the knob to go back one level without saving, and from the list to close the menu. After 15 seconds of no input it closes by itself without saving.

| Item | Values | Stored in |
|---|---|---|
| Idle temp | 50 to 200 °C | Iron |
| Idle after | Off, 5 to 60 s | Iron |
| Sleep after | 5 to 60 s | Iron |
| Temp offset | -20 to +20 °C | Iron |
| Units | C or F | Station |
| Knob step | 1, 5 or 10 degrees | Station |
| Brightness | Low, Mid, High | Station |
| Wi-Fi | Address and code. Press again to forget the home network | Station |
| Info | Raw sensor values and firmware version | |

`Units` changes only what the station shows. The iron's own unit setting stays as it is, and the station converts. If the two differ, saved temperatures are rounded to the nearest degree of the iron's unit.

After saving, the station reads the value back from the iron and shows `NOT SAVED` if it differs. `--` means that the iron is not connected or did not report the value.

The menu cannot turn sleep off, because a forgotten iron would stay hot. The display dims after 30 seconds of rest, when the iron is not heating or not connected and nobody uses the knob. After 5 minutes it turns off to spare the OLED, but not while the tip is above 50 °C. The knob or a heating iron wakes it. The first turn or press only wakes the display.

## Bill of materials

**Electronics**

| Qty | Part | Notes |
|---:|---|---|
| 1 | ESP32-S3 Super Mini | |
| 1 | OLED display, 0.91", 128x32, I2C | SSD1306 |
| 1 | Rotary encoder module with push button, and a knob | Pins GND, S1, S2, KEY, VCC |
| 1 | DC-DC step-down module, 20 V to 5 V | Set the output to 5.0 V before connecting the ESP32 |
| 2 | Panel-mount USB-C socket | 14.4 x 5.5 mm opening, with CC1 and CC2 broken out. The output socket also needs D+ and D- |
| 1 | USB-C plug with VBUS, GND, D+ and D- | Goes into the ESP32's own port |
| 2 | WAGO 221-413 connector | One for VBUS, one for GND |
| 1 | Protoboard, 3 x 7 cm | Main board |
| 1 | Protoboard, 2 x 8 cm | Front board |
| | Connectors with cables | Optional, for the display, the encoder and the USB ports |
| | Wire | Thick for VBUS and GND, thin for signals |

**Case**

| Qty | Part | Notes |
|---:|---|---|
| 1 | Printed body, lid, hook and hook plate | See [Case](#case) |
| 2 | M3 heat-set insert | 4.2 mm outer diameter |
| 2 | M3 x 8 countersunk screw | Lid |
| 1 | M3 x 10 countersunk screw with washer and nut | Hook for the iron |
| 4 | M2.5 heat-set insert | 3.5 mm outer diameter, up to 4 mm long |
| 4 | M2.5 x 6 screw | Main board |
| 4 | Self-adhesive foot | 11.5 x 3 mm |
| 2 | M2 x 6 screw with nut | Front board |

## Wiring

![Wiring diagram](img/schematic.svg)

**Power and USB**

| From | To |
|---|---|
| Input VBUS, GND | Output VBUS, GND, and the DC-DC input. Use thick wire |
| Input CC1, CC2 | Output CC1, CC2, straight through |
| Input D+, D- | Not connected |
| DC-DC output, 5 V | VBUS and GND of the ESP32's USB-C port |
| Output D+, D- | D+ and D- of the ESP32's USB-C port |

**ESP32-S3 pins**

| Signal | GPIO |
|---|---|
| OLED SDA | 8 |
| OLED SCL | 9 |
| Encoder KEY | 10 |
| Encoder S2 | 11 |
| Encoder S1 | 12 |

Connect VCC of the OLED and of the encoder module to 3V3, not to 5 V. The encoder's outputs follow its supply voltage, and the ESP32's inputs are not 5 V tolerant.

## Board layout

This is how the prototype is laid out. Other arrangements work too, as long as the parts fit the case.

**Main board, 3 x 7 cm**

![Main board layout, seen from the component side](img/main_board.svg)

| Pads | Connection |
|---|---|
| J10, G10 | DC-DC output, plus and minus |
| J02, G02 | DC-DC input, plus and minus, from the WAGO connectors |
| S08, S09 | ESP32 3V3 and GND, to the front board |
| S02 to S06 | ESP32 GPIO8 to GPIO12, to the front board |

**Front board, 2 x 8 cm**

![Front board layout, seen from the front](img/front_board.svg)

The cables to the main board leave from the back.

## Wi-Fi

The station's web page shows live readings, connects the station to your home network and updates its firmware.

| First setup | At home | After an update |
|---|---|---|
| ![Choosing the home network](img/web_setup.png) | ![Live readings and firmware update](img/web_home.png) | ![Confirming the new firmware](img/web_update.png) |

1. Press the knob until the Wi-Fi screen appears. It shows the network name `FauxHub`, the page address and an 8-digit password.
2. Join that network with a phone or computer and open `http://192.168.4.1`.
3. Enter the station code, which is the same 8 digits, then choose your home network and enter its password.
4. The Wi-Fi screen now shows the station's address in your home network. The `FauxHub` network turns off a little later.

If the home network is not available, the `FauxHub` network comes back by itself and the station keeps trying to reconnect. The home network must be 2.4 GHz.

The top of the page shows the same readings as the main screen: temperature, setpoint, power, supply voltage and state. They update about twice a second and fade if the station stops answering. Seeing them does not need the code.

The **Raw data from the iron** link at the bottom of the page shows the iron's last replies as they are, which helps with debugging.

The code is made up by the station on its first start. Changing the network or the firmware always requires it. The page uses plain HTTP, so use it only in a network you trust.

## Firmware

The firmware is an ESP-IDF project in [`src`](src), built and checked with ESP-IDF v5.5.7. The first build needs internet access to download the libraries.

```sh
cd src
idf.py set-target esp32s3
idf.py build
```

The build makes one file, `build/fauxhub-firmware.bin`. It works both ways: over USB and on the station's web page.

### Updating from the browser

1. Build the firmware, open the station's page and choose `build/fauxhub-firmware.bin`.
2. After the upload the station restarts with the new version on trial. The iron keeps its own temperature control during this time.
3. Check that everything works and press **Keep** within 3 minutes. **Go back** returns the old version at once.

If you do not press **Keep**, or the new version crashes or loses power before that, the station goes back to the old one. This way a bad build cannot lock you out of the update page.

The very first installation has to be done over USB. A build with a different flash layout (`partitions.csv`) also needs USB, and the page refuses it. Change `PROJECT_VER` in `src/CMakeLists.txt` for each build to tell versions apart on the page.

### Flashing over USB

```sh
esptool.py --chip esp32s3 -p PORT write_flash 0x0 build/fauxhub-firmware.bin
```

This also erases the saved Wi-Fi network and makes a new station code. Use `idf.py -p PORT flash` to keep them.

**Disconnect the power supply before connecting a computer.** A USB-C PD supply turns VBUS off when the iron is unplugged, but a non-standard supply may keep 20 V on the line that both sockets share.

Connect the computer before the station gets power. At startup the firmware looks for a computer and leaves USB free for flashing if it finds one. Otherwise it becomes a USB host for the iron. In that mode, logs go to TX (GPIO43) at 115200 baud.

If the port does not appear, hold BOOT, tap RESET and release BOOT.

| File | Contents |
|---|---|
| `src/main/main.c` | Hardware setup, encoder, USB host and talking to the iron |
| `src/main/iron_parse.c` | Parsing the iron's replies |
| `src/main/setpoint.c` | Setpoint logic: delay, sending and confirmation |
| `src/main/ui.c` | Display screens |
| `src/main/menu.c` | Settings menu |
| `src/main/screen.c` | When the display dims and turns off |
| `src/main/cfg.c` | The station's own settings |
| `src/main/wifi.c` | Own network, home network and saved settings |
| `src/main/web.c`, `src/main/index.html` | Web page, updates and return to the old version |
| `src/main/net_util.c` | Checks of data received from the network |
| `src/partitions.csv` | Flash layout with two copies of the firmware |
| `src/main/idf_component.yml` | Libraries that the first build downloads, U8g2 among them |

## Case

![Case with the lid lifted](img/case_open.png)

| File | Part |
|---|---|
| [`stl/body.stl`](stl/body.stl) | Body with the front panel, sockets and board mounts |
| [`stl/lid.stl`](stl/lid.stl) | Lid |
| [`stl/hook.stl`](stl/hook.stl) | Button on the right side that holds the iron by its wire clip |
| [`stl/hook_plate.stl`](stl/hook_plate.stl) | Plate behind the hook. Its pegs sit in the air slots and keep the hook from turning |

![The hook on the right side](img/case_hook.png)

![Inside the case, simplified](img/case_inside.png)

The pictures are renders of the 3D model. Signal wires are left out.

Print the parts as they lie in the files. Use supports for the display window and the USB-C openings. Use 8 walls for all of them: the parts come out almost solid, and the extra weight is small.

Assembly order:

1. Screw the main board onto its four posts.
2. Drop an M2 nut into each slot in the lower front corners, slide the front board down into the slots behind the panel, and fix it with two M2 x 6 screws from below.
3. Snap in the two USB-C sockets and connect the wires.
4. Fit the hook: put the pegs of the hook plate into the two air slots below the hole, put the square end of the hook into the plate, then add the M3 x 10 screw from outside and the washer and nut inside.
5. Lower the lid about 1 mm back, slide it forward until the front hooks catch, then tighten the two M3 screws from below. The rear feet cover them.
6. Push the knob on, leaving about 1 mm between it and the bottom of its recess, so that the button can be pressed.

## Known limitations

- The iron gets power in only one of the two orientations of a USB-C plug, because the CC lines are wired straight through. If it does not turn on, flip one plug.

## Safety

The power path carries up to 20 V and several amps. Check polarity and look for shorts before connecting the iron, and watch the sockets and connectors for heat during the first run. Do not leave a hot iron unattended.

## Credits

- [iFixit/FixHub](https://github.com/iFixit/FixHub): documentation of the iron's serial commands and the offline configurator that the protocol code follows. Published under CC BY-NC 4.0.
- [U8g2](https://github.com/olikraus/u8g2) by Oliver Kraus: display library, see its [license](https://github.com/olikraus/u8g2/blob/master/LICENSE).
- [ESP-IDF](https://github.com/espressif/esp-idf) and Espressif's `usb_host_cdc_acm` and `led_strip` components.

## License

The firmware, the case models and the drawings are released under the [MIT License](LICENSE).

Third-party parts keep their own licenses. U8g2 is downloaded during the build. It is under the two-clause BSD license, and its fonts have separate terms listed in its license file. The code that talks to the iron follows iFixit's published configurator, which is under CC BY-NC 4.0 (non-commercial).
