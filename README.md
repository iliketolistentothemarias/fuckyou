# Glimpse 2.3 with camera firmware 2.3.1

[Windows x64 installer](https://github.com/iliketolistentothemarias/fuckyou/releases/download/v2.3.0/Glimpse-2.3-Windows-x64-Setup.exe) · [Android APK](https://github.com/iliketolistentothemarias/fuckyou/raw/refs/heads/main/Glimpse-2.3-Android.apk) · [Arduino sketch ZIP](https://github.com/iliketolistentothemarias/fuckyou/releases/download/v2.3.1/Glimpse-Camera-2.3.1.zip) · [All releases](https://github.com/iliketolistentothemarias/fuckyou/releases)

It's only for fucking cucks.

Both apps use the same camera firmware. Installations automatically enroll with the live Glimpse service and AI requests can incur charges for the owner. Use only with permission. The Windows installer is unsigned and the Android APK is debug-signed.

| XIAO ESP32-S3 Sense camera | Standard photo | Zoom target |
| --- | --- | --- |
| OV3660 | 1600 × 1200 | 1600 × 1200 by default |
| OV5640 | 1600 × 1200 | 2560 × 1920 |

The ESP32 probes the sensor at startup. Leave the camera pins unchanged. If you change camera modules, disconnect power first and restart the board after reconnecting the ribbon. The board can fall back to 1600 × 1200 when full resolution fails. The OV3660 now stays at 1600 × 1200 during re-shots. Setting FULL_RESOLUTION to 1 opts into 2048 × 1536 for every OV3660 shot and may bring back capture failures.

## Android capture or zoom re-shot failed with HTTP 503

Keep the 2.3 APK. Flash **2.3.1** to the affected board using the steps below. Leave **Erase All Flash** disabled to preserve saved Wi-Fi settings. After reboot, check Serial Monitor at 115200 for **Glimpse 2.3.1**, **Camera ready** and **Hello -> 200**. Test a normal photo, a zoom re-shot, then another normal photo.

If a frame fails, the board tries a single 800 × 600 JPEG. Without PSRAM it tries 320 × 240. In recovery mode Watch is unavailable, zoom returns one standard frame and Home may omit the model. Restart the board to leave recovery mode. If the sensor fails to initialize, the board retries every 10 seconds while connected. If failures persist, disconnect power before reseating the camera and expansion board. Share the camera initialization error code or the camera status fields `init_error`, `recovery`, `capture_size` and `free_psram`. Keep Wi-Fi credentials private.

## 1. Upload the sketch once per board

1. Download the Arduino sketch ZIP above and extract it. Keep **cuff_camera.ino** and **Config.h** together in the **cuff_camera** folder. You can leave secrets.h.example untouched.
2. With the power disconnected, attach the camera and Wi-Fi antenna. Connect a USB data cable to the computer.
3. Open Arduino IDE 2. Under Boards Manager install **esp32 by Espressif Systems** version **4.0.0**. Open **cuff_camera/cuff_camera.ino**.
4. Choose the USB port that appears for the board, such as COM5, and apply the Tools settings below.
5. Click **Upload**. Wait for **Done uploading**. Reselect the port if it changes after reset.

| Tools setting | Value |
| --- | --- |
| Board | XIAO_ESP32S3 |
| PSRAM | OPI PSRAM |
| USB Mode | Hardware CDC and JTAG |
| USB CDC On Boot | Enabled |
| Flash Size | 8 MB |
| Erase All Flash Before Sketch Upload | Disabled |

## 2A. Connect to Windows 10 or 11

1. Quit any earlier Glimpse instance from the system tray. Install Glimpse 2.3 and open it. Use **Home → Start Glimpse** to open the camera setup screen.
2. Choose **Open Mobile hotspot** or go to **Windows Settings → Network & internet → Mobile hotspot**. Share your internet connection over Wi-Fi. Under Properties, edit the network band to **2.4 GHz** if available. Use a private name and password. Turn the hotspot on and keep it on. Disable automatic hotspot shutoff if Windows turns it off before the board joins.
3. In Glimpse, click **Refresh adapters**. Choose the adapter for the hotspot, often **192.168.137.1**. If unsure, run `ipconfig` in Command Prompt and look for the IPv4 address of the Local Area Connection adapter that appeared when you turned on the hotspot. Select that adapter and click **Start Glimpse** on the Cameras screen.
4. If Windows asks about the firewall, allow Glimpse on the trusted private hotspot only. It listens on TCP port 8080. The ESP32 sends check-ins to the hotspot gateway, so joining an ordinary router along with your PC will not work for this setup.
5. Leave Glimpse running. Use the **Windows hotspot** name and password in step 3 below. Do not use your home router password or the Android app's network for this Windows setup.

Closing the window keeps Glimpse in the system tray. Click the tray icon to reopen or choose Quit Glimpse to exit. Settings has launch at sign-in, always on top and keep-awake options. Hiding the window stops Watch, webcam preview and phone pairing.

## 2B. Connect to Android instead

Install the APK on Android 8 or newer. Enable Wi-Fi and internet access, tap **Start Glimpse** and grant the Wi-Fi Direct permissions. Keep the app running and use the name and password from **Camera network** on Home in the next step.

## 3. Save Wi-Fi settings in Arduino Serial Monitor

Open **Tools → Serial Monitor**. Choose **115200 baud** and **New Line**. In the Message box, send one line with the actual hotspot or Android camera network credentials. For example, if the Windows hotspot is named GlimpsePC and its password is ExamplePass42, send

```text
SET aarav|GlimpsePC|ExamplePass42
```

Replace both example values. Keep the space after SET and the two vertical bars. Do not include quotes. The network name must be 1–32 bytes without vertical bars. The password must be 8–63 bytes. Keep the serial history private.

For three cameras, connect one USB board at a time. Use IDs **aarav**, **ameya** and **ani**. Use the same hotspot credentials on all three if they share a Windows PC. Give each board its own host's credentials if using separate PCs or phones. Send another SET line to change hosts without reflashing. Send `RESET WIFI` to remove the USB profile and restore compiled defaults.

## 4. Verify your camera

- Look for **Camera ready** with the detected model, then **Connected** and **Hello -> 200**. If you missed startup messages, press Reset once with Serial Monitor open.
- In Windows, go to **Cameras → Preferred camera**, choose the board and click **Diagnostics**. Confirm the ID, sensor and zoom size. On Android, check the **Camera** row on Home.
- Take a normal photo, then turn on zoom and use **Read the text** with a printed page. Take another normal photo afterward to check that the camera returned to standard mode. Confirm the image before sending it.
- The app selects one camera at a time. If the preferred board is unavailable, another connected board may be selected. Check the ID before capturing.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| No network found | Confirm the host hotspot is on, uses 2.4 GHz and matches the SET command exactly. |
| Connected but no Hello 200 | Check the listener, hotspot adapter and private firewall rules. Quit older copies using port 8080. |
| Sensor unavailable | Power off, reseat the camera module and verify OPI PSRAM. |
| Zoom reports 1600 × 1200 | Expected on OV3660. For OV5640, check PSRAM and power, then restart. |
| Board name appears on the wrong device | Resend SET with the correct network and a unique board ID. |

For wired buttons, copy secrets.h.example to secrets.h locally and set USE_BUTTONS to 1 before uploading. D0 captures, D1 repeats and D3 stops. Keep private credentials out of Git.

## SHA-256 checksums

```text
3e859f89e9570bb2838d1c98a69f220e90be8bf412d2212474313d16721ec33b  Glimpse-2.3-Windows-x64-Setup.exe
50ca5a974ae913b3fa2bfbec901fb5d1dd889bbc45b347bed1669be3600b1b86  Glimpse-2.3-Android.apk
```
