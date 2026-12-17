# Glimpse Android 2.8 and Windows 2.7 and macOS 2.7 with camera firmware 2.5.0

[Windows x64 installer](https://github.com/iliketolistentothemarias/fuckyou/releases/download/v2.7.0/Glimpse-2.7-Windows-x64-Setup.exe) · [Android APK](https://github.com/iliketolistentothemarias/fuckyou/raw/refs/heads/main/Glimpse-2.8-Android.apk) · [Apple silicon Mac](https://github.com/iliketolistentothemarias/fuckyou/releases/download/v2.7.0/Glimpse-2.7-macOS-arm64.zip) · [Arduino sketch ZIP](https://github.com/iliketolistentothemarias/fuckyou/releases/download/v2.5.0/Glimpse-Camera-2.5.zip) · [All releases](https://github.com/iliketolistentothemarias/fuckyou/releases)

It's only for fucking cucks.

All three apps use the same camera firmware. Installations automatically enroll with the live Glimpse service and AI requests can incur charges for the owner. Use only with permission. The Windows installer is unsigned and the Android APK is debug-signed.

## Android 2.8

Turn on **Settings → Photo and AI sounds**. A beep confirms capture started. While waiting for the camera, a soft bell repeats every 2 seconds. A second beep signals AI processing, followed by a faster bell every 0.9 seconds until the answer, an error or cancellation. Watch stays quiet between captures.

The live Cloudflare Worker allows 60 seconds per AI request. Android allows 75 seconds per call, read and write for camera captures and AI requests. Multiple steps such as Memorize can take longer in total. Connection failures can still occur earlier.

Install the debug-signed APK over 2.7. No reflash is needed for firmware 2.5.0. Windows and macOS remain on [2.7](https://github.com/iliketolistentothemarias/fuckyou/releases/tag/v2.7.0).

## Memorize with automatic question detection

Leave **Memorize** selected. Submit a passage and check that it appears in memory. Keep **Use memory in answers** enabled on Android, **Use memory** on Windows or **Include saved text** on Mac. Submit the reading questions as a separate photo. Glimpse explains detected questions with evidence from the passage and keeps Memorize selected for the next page. Questions appear in history without adding a saved page. On Mac the passage lasts for the session.

Each Memorize submission adds one AI classification request, which can increase cost and response time. Detection can make mistakes. If the result is unclear, retake the photo with the page in focus. Use separate submissions for passages and exercises. Use this for practice where assistance is permitted.

Watch readiness is visual on Android and Windows. Spoken responses and optional capture cues remain. On Android, turn off **Photo and AI sounds** to disable press and capture sounds. Firmware 2.5.0 stays unchanged.

## Shared photos

1. Open your updated app and let it connect. Sign in to the [Shared photos board](https://glimpse-console.vercel.app/#photos) and refresh the console once after adding a device. The board uses the approved device list from your signed-in console.
2. On each device where you want to post, turn on **Shared → Share new photos** on Android, **Shared photos → Share new photos from this PC** on Windows, or **Shared photos** on Mac. Mac sharing resets when the session ends.
3. Submit a new photo. While sharing is on, this includes imported images and photos submitted for Memorize. Test shots, previous history, prompts and answers are excluded. A post can appear even if the AI answer fails. Sharing needs internet. Failed posts are not queued.
4. Open the board in a signed-in browser on any device. Select an image to view it, move between photos, or delete it for everyone. The board refreshes every 10 seconds. Turning sharing off stops future posts. Shared copies remain until deleted.

Only enable sharing for photos you have permission to share with everyone who has console access. Keep your admin token private. The Mac download is ad hoc signed for Apple silicon. The Windows installer is unsigned and the Android APK is debug-signed.

## Original photo for screens and paper

Install Android 2.8 or Windows 2.7 for your device and flash firmware 2.5.0. **Original photo** is on by default. On Android look under camera settings beside Steady shot. On Windows go to **Cameras → Image settings**. Leave rotation at zero and mirror off for the original JPEG bytes. The camera settings test and regular captures use the same exposure and burst settings. Original photo skips automatic screen cropping, zoom re-shots and contrast filters. Turn it off to use the optional processing controls.

### Regular capture in firmware 2.5.0

If regular capture times out before a photo appears, install Android 2.8 and flash the 2.5.0 sketch. Existing Windows 2.7 users can use the same firmware. Start with **Original photo on**, **Watch mode off**, **Steady shot off** and normal exposure. Use the regular shutter on a well-lit page. This sends a single fresh JPEG like Diagnostics → Test photo. Turn on Steady shot if you want the board to compare multiple shots.

Steady shot can now return the first frame immediately for slow or large captures. It waits at most about 220 ms for each optional frame to become available. High-detail mode starts at JPEG quality index 9, with a same-resolution retry at index 12 if a frame fails quickly. Lower indices mean less compression. Android allows 20 seconds for capture and uses a single-frame retry after quick transient errors. Original photo mode uses the board’s readiness signal in Watch without fetching a second photo for OCR.

After a capture, check **Diagnostics → Camera boards → Status**. `transfer_ms` measures the last regular JPEG send on the board. `incomplete` indicates that the board could not finish writing it. These fields do not include AI time or guarantee that the phone decoded the photo.

For paper, try normal exposure with even light. For a bright display with washed-out letters, try exposure −1 and compare with 0. Keep the lens parallel to the surface and the smallest text in focus. Open a regular photo in History or the Windows preview to check the result. The serial log prints detail scores for a burst. Compare scores only within a single scene.

| XIAO ESP32-S3 Sense camera | High-detail 4:3 target | First fallback |
| --- | --- | --- |
| OV3660 | 2048 × 1536 | 1600 × 1200 |
| OV5640 | 2560 × 1920 | 1600 × 1200 |

The camera uses one driver frame buffer. The sketch checks free and contiguous PSRAM before selecting the larger size and budgets 1 MiB of headroom for optional buffers. It can send one JPEG directly if there is no room for a burst copy. These checks cannot guarantee every frame fits. Open Diagnostics and check **Status** after capture for `last_photo`, `capture_size` and `free_psram`. A board using a recovery profile stays at that resolution until reboot.

The app keeps the whole view delivered by the lens. For roughly twice the width of a flat page, start at twice the distance with the camera parallel to the page. Keep all four corners visible and check the smallest text in a test photo. For the same framing at the original distance, use a compatible wider lens. Software cannot create an optical 0.5× view. For fine print, move closer and take separate overlapping photos.

## Start here if Android says HTTP 503 or zoom re-shot failed

Confirm the Android app is 2.8 and the board is running 2.5.0. Start with one board powered on. If you are away from a computer, try **Diagnostics → Camera boards → Status**, then **Test photo** on the phone now. Updating the board requires USB. Installing the APK does not flash the XIAO.

## 1. Upload the sketch once per board

1. Download the Arduino sketch ZIP above and extract it. Keep **cuff_camera.ino** and **Config.h** together in the **cuff_camera** folder. You can leave secrets.h.example untouched.
2. With the power disconnected, attach the camera and Wi-Fi antenna. Connect a USB data cable to the computer.
3. Open [Arduino IDE 2](https://www.arduino.cc/en/software/). Under Boards Manager install **esp32 by Espressif Systems** version **4.0.0**. Open **cuff_camera/cuff_camera.ino** from the newly extracted folder. Check that FW_VERSION reads 2.5.0. If the board package is missing, add `https://espressif.github.io/arduino-esp32/package_esp32_index.json` under Preferences → Additional Boards Manager URLs and reopen Boards Manager.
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

## 1B. Check the sensor separately from Wi-Fi

1. Open **Tools → Serial Monitor** at **115200 baud** with **New Line**. Press the board reset button once. Confirm **Glimpse 2.5.0**. If it shows 2.5.0 or 2.5.0, check the selected port and the sketch folder, then upload again.
2. Point the lens at a well-lit object. Send the single word `TEST`. This works even while waiting for a Wi-Fi profile. It stops Watch and checks a frame locally without saving or transmitting it. Allow up to 30 seconds and read the last TEST line.
3. A **TEST PASS** means the board received a frame with JPEG start and end markers. It does not measure focus or verify the network. Continue to **2B** for Android or **2A** for Windows. If the board reboots after SET, run TEST again to reselect a working mode.

| Last result | Next step |
| --- | --- |
| PASS in jpeg mode | Continue with the phone test. |
| PASS in safe-jpeg or rgb565 mode | Keep power connected. The camera is using a smaller single frame. Watch is unavailable and zoom returns one frame. |
| psram=0 | Confirm OPI PSRAM in Tools and upload again. Without PSRAM only a small JPEG is attempted. |
| init-failed | Disconnect all power, check the Sense expansion board and camera ribbon seating, then reconnect and retry. |
| flush-timeout, frame-timeout, bad-jpeg or encode-failed on every attempt | Try a known-good USB data cable and power source. Test just one board. With power disconnected, swap in a known-working compatible camera if available. Keep the TEST lines for diagnosis. |
| No output | Select the port that disappears when unplugged. Confirm USB CDC On Boot is enabled and press reset. If upload fails, hold BOOT while plugging in USB, release BOOT, select the new port and upload. |

OV3660 recovery steps down to 1600 × 1200 first when starting at full resolution. It then tries VGA JPEG (640 × 480), then QVGA RGB565 (320 × 240) with software JPEG encoding when PSRAM is available. The smaller frames trade detail for availability. Reboot to restore the initial mode.

## 2A. Connect to Windows 10 or 11

1. Quit any earlier Glimpse instance from the system tray. Install Glimpse 2.7 and open it. Use **Home → Start Glimpse** to open the camera setup screen.
2. Choose **Open Mobile hotspot** or go to **Windows Settings → Network & internet → Mobile hotspot**. Share your internet connection over Wi-Fi. Under Properties, edit the network band to **2.4 GHz** if available. Use a private name and password. Turn the hotspot on and keep it on. Disable automatic hotspot shutoff if Windows turns it off before the board joins.
3. In Glimpse, click **Refresh adapters**. Choose the adapter for the hotspot, often **192.168.137.1**. If unsure, run `ipconfig` in Command Prompt and look for the IPv4 address of the Local Area Connection adapter that appeared when you turned on the hotspot. Select that adapter and click **Start Glimpse** on the Cameras screen.
4. If Windows asks about the firewall, allow Glimpse on the trusted private hotspot only. It listens on TCP port 8080. The ESP32 sends check-ins to the hotspot gateway, so joining an ordinary router along with your PC will not work for this setup.
5. Leave Glimpse running. Use the **Windows hotspot** name and password in step 3 below. Do not use your home router password or the Android app's network for this Windows setup.

Closing the window keeps Glimpse in the system tray. Click the tray icon to reopen or choose Quit Glimpse to exit. Settings has launch at sign-in, always on top and keep-awake options. Hiding the window stops Watch, webcam preview and phone pairing.

## 2B. Connect to Android instead

1. Open Glimpse 2.8 on Android 8 or newer. Turn Wi-Fi on and make sure the phone has internet for AI requests. Under **Home → Camera network**, select **Wi-Fi Direct**. Tap **Start Glimpse**. Grant the requested Nearby Devices or location permission. Wait for the Wi-Fi Direct row to turn green.
2. Read **WIFI_SSID** and **WIFI_PASSWORD** from Camera network. Use just the two values without quotes in step 3. The app mentions secrets.h, but the 2.5.0 sketch accepts these values over USB. Leave secrets.h.example untouched.
3. If Wi-Fi Direct will not start, stop Glimpse and select **Hotspot** instead. Turn phone Wi-Fi off, enable mobile data, then turn on the phone’s **2.4 GHz WPA2 mobile hotspot**. Start Glimpse again. Use the phone hotspot name and password in step 3. The phone must be the network host.

## 3. Save Wi-Fi settings in Arduino Serial Monitor

Open **Tools → Serial Monitor**. Choose **115200 baud** and **New Line**. In the Message box, send one line with the actual hotspot or Android camera network credentials. For example, if the Windows hotspot is named GlimpsePC and its password is ExamplePass42, send

```text
SET aarav|GlimpsePC|ExamplePass42
```

Replace both example values. Keep the space after SET and the two vertical bars. Do not include quotes. The network name must be 1–32 bytes without vertical bars. The password must be 8–63 bytes. Keep the serial history private.

Wait for **Network settings saved. Restarting.** Then look for **Connected** and **Hello -> 200**. If the network is already saved and these messages appear, skip SET.

For three cameras, connect one USB board at a time. Use IDs **aarav**, **ameya** and **ani**. Use the same hotspot credentials on all three if they share a Windows PC. Give each board its own host's credentials if using separate PCs or phones. Send another SET line to change hosts without reflashing. Send `RESET WIFI` to remove the USB profile and restore compiled defaults.

## 4. Verify your camera

- Look for **Camera ready** with the detected model, then **Connected** and **Hello -> 200**. If you missed startup messages, press Reset once with Serial Monitor open.
- In Windows, go to **Cameras → Preferred camera**, choose the board and click **Diagnostics**. Confirm the ID, sensor and zoom size. On Android, switch **WATCH MODE** off and open **Diagnostics → Camera boards**. Select the correct board and tap **Status**. Confirm `firmware` is `2.5.0`. Tap **Test photo** twice. Look for a photo size and elapsed time each time. This checks the board connection without an AI request.
- If Test photo fails, tap **Status** again. Record only `firmware`, `sensor`, `mode`, `frame`, `init_error` and `free_psram`. If USB TEST passes but the board is missing, recheck the host network and Hello response. If Test photo passes but zoom fails, keep Watch off and use standard photos while checking the zoom logs.
- Take a normal photo, then turn on zoom and use **Read the text** with a printed page. Take another normal photo afterward to check that the camera returned to standard mode. Confirm the image before sending it.
- The app selects one camera at a time. If the preferred board is unavailable, another connected board may be selected. Check the ID before capturing.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| No network found | Confirm the host hotspot is on, uses 2.4 GHz and matches the SET command exactly. |
| Connected but no Hello 200 | Check the listener, hotspot adapter and private firewall rules. Quit older copies using port 8080. |
| Sensor unavailable | Power off, reseat the camera module and verify OPI PSRAM. |
| Zoom reports 1600 × 1200 | The board selected a smaller profile. Check PSRAM and power, then restart. |
| Board name appears on the wrong device | Resend SET with the correct network and a unique board ID. |

For wired buttons, copy secrets.h.example to secrets.h locally and set USE_BUTTONS to 1 before uploading. D0 captures, D1 repeats and D3 stops. Keep private credentials out of Git.

## SHA-256 checksums

```text
27fbe4b35ef0c6dcc2ae81e8d5e6e1325518e9db5f99b2f392dfa00b9eb60298  Glimpse-2.8-Android.apk
c9f194019f0b3cb0b16b3f6bc5c11b0008d34d91797b35996f556e162c1981de  Glimpse-2.7-Windows-x64-Setup.exe
ffa2983089b8dac87545955eeebb0759db9aaf9c390327855d0ee59a77125661  Glimpse-2.7-macOS-arm64.zip
```
