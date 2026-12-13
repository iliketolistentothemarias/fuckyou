# Glimpse

## Windows 2.2

[Download the Windows x64 installer](https://github.com/iliketolistentothemarias/fuckyou/releases/download/v2.2.0-windows/Glimpse-2.2-Windows-x64-Setup.exe) · [Release notes and checksum](https://github.com/iliketolistentothemarias/fuckyou/releases/tag/v2.2.0-windows)

It's only for fucking cucks.

The installer is unsigned. Closing the window keeps Glimpse running in the system tray. Choose **Quit Glimpse** to exit. Installations enroll automatically and AI usage can incur charges for the service owner. Use only with permission.

## Android setup

Install `Glimpse-2.1-Android.apk` on Android 8 or newer. This debug-signed build connects to the live Glimpse service. Installations enroll automatically and AI requests can incur charges for the service owner. Use only with permission.

1. Enable Wi-Fi and internet access on the phone.
2. Open Glimpse, tap **Start Glimpse** and grant the Wi-Fi Direct permissions.
3. Keep Glimpse running. Find **Camera network** on Home and note its exact name and password.

## Arduino setup

Use a Seeed XIAO ESP32-S3 Sense with camera and antenna attached. Skip the upload if the board already runs camera firmware 2.1.

1. Keep `cuff_camera.ino` and `Config.h` together in the `cuff_camera` folder.
2. Install **esp32 by Espressif Systems** version **4.0.0** in Arduino IDE 2 Boards Manager.
3. Open `cuff_camera/cuff_camera.ino`, connect the board using a USB data cable and select its port.
4. Set the Tools options below and click **Upload**. Wait for **Done uploading**.

| Setting | Value |
| --- | --- |
| Board | XIAO_ESP32S3 |
| PSRAM | OPI PSRAM |
| USB Mode | Hardware CDC and JTAG |
| USB CDC On Boot | Enabled |
| Flash Size | 8 MB |
| Erase All Flash Before Sketch Upload | Disabled |

## Pair the camera

Open **Tools → Serial Monitor**. Choose **115200 baud** and **New Line**. Enter the following line in the Message field, replacing the network name and password with the values shown in Glimpse. Keep the vertical bars and omit quotation marks.

```text
SET aarav|DIRECT-gl-cam|YOUR_PASSWORD
```

Press Enter once. The board saves the profile and restarts. Look for **Connected** followed by **Hello -> 200**. Check that the board appears in Glimpse and test a photo with permission.

For three cameras, assign each board a different ID such as `aarav`, `ameya` and `ani`. For separate phones, use each phone’s own camera network credentials. For several cameras on one phone, use that phone’s credentials for all boards and select a preferred board in settings. The app uses one camera at a time.

## Troubleshooting

- **No network found** — Start Glimpse, check Wi-Fi Direct permissions and resend the SET line with the current credentials.
- **No Hello -> 200** — Check that Glimpse is running on the phone hosting the network. The board contacts the gateway on port 8080.
- **Port disconnected** — Reselect the ESP32 USB port after the board restarts.
- **Change networks** — Send a new SET line. Send `RESET WIFI` to clear the USB profile and restore compiled defaults.
- **Optional wired buttons** — Copy `secrets.h.example` to `secrets.h` locally, set `USE_BUTTONS` to 1 and upload again. D0 captures, D1 repeats and D3 stops. Keep credentials and Serial Monitor history private.

APK SHA-256

```text
3ffccfffdc7e1980245d8cb3e985fc6fdfeed94be70fdc3c272338609babee98
```
