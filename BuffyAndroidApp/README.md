# Buffy Bridge Android App

Native Android app (Kotlin, no third-party libraries) that reads the
Buffy-Bridge-32E over Bluetooth Low Energy (BLE GATT).

The firmware side is `Buffy-bridge32E/Buffy-bridge32E.ino` (BLE section).
The four data characteristics are read-only. The app can also switch the bridge
Wi-Fi on/off over one secure (paired) control characteristic. The app cannot
send CAN frames or change the bridge/heater state.

## BLE interface

Device name: `Buffy-Bridge-32E`

Service UUID: `6f1a0001-7d3b-4c2e-9b41-425546465900`

| Characteristic | UUID | Data |
|---|---|---|
| Status | `6f1a0002-7d3b-4c2e-9b41-425546465900` | JSON: live mode, phase, heater state/fault, Firefly mode/ambient/setpoint, DS18B20, battery flag, counters |
| Battery | `6f1a0003-7d3b-4c2e-9b41-425546465900` | JSON: 12 V chassis battery volts, age, updates |
| Temperature | `6f1a0004-7d3b-4c2e-9b41-425546465900` | JSON: DS18B20 C/F, Firefly ambient F, Firefly setpoint F |
| DC values | `6f1a0005-7d3b-4c2e-9b41-425546465900` | JSON: house battery, SOC, BMS charger, charger, inverter |
| Control (secure) | `6f1a0006-7d3b-4c2e-9b41-425546465900` | **Write** text `wifi on` / `wifi off`; **read** JSON reply `{"ok":true,"wifiOn":false,"msg":"..."}`. Needs pairing (bonded + encrypted). |

The four data characteristics support READ and NOTIFY and are open (no pairing).
The firmware refreshes the JSON values once per second (status JSON has
`wifiOn: true/false`) and notifies subscribed clients. Values are under 480
bytes, so the app requests an ATT MTU of 512.

### Pairing and Wi-Fi control

- BLE pairing: LE Secure Connections + bonding + passkey (MITM). ESP32 has no
  screen, so the phone shows the code prompt. The code is 6 digits (Bluetooth
  only allows digits): default `222333`, the phone keypad form of the AP default
  `abcdef`. Change it on the bridge web `/settings` page (field "BLE Pair Code") or
  with USB serial `paircode 123456`. Changing the code clears all paired phones.
- The control characteristic requires a paired phone. BLE still cannot send CAN
  frames or change bridge/heater state.
- Wi-Fi OFF is saved across reboots. Turn it back on from the app (paired) or
  USB serial `wifi on` (works even when DEBUG is OFF). Serial commands:
  `wifi on|off|status`, `paircode <6 digits>`, `pairclear`.

## Layout

- `app/src/main/java/com/buffy/bridge/MainActivity.kt` — main page: house battery graphic, 12 V chassis battery bar, temperatures, scan/connect buttons, **Status** button
- `app/src/main/java/com/buffy/bridge/StatusActivity.kt` — Status page: full JSON from all 4 characteristics, refreshed each second
- `app/src/main/java/com/buffy/bridge/SettingsActivity.kt` — app settings: normal range for each battery value (red when out of range)
- `app/src/main/java/com/buffy/bridge/AppSettings.kt` — saves those ranges on the phone (SharedPreferences)
- `app/src/main/java/com/buffy/bridge/GaugeViews.kt` — drawn views: battery icon filled by SOC %, voltage bar (10–15 V)
- `app/src/main/java/com/buffy/bridge/BridgeData.kt` — last JSON values shared between the two pages
- `app/src/main/java/com/buffy/bridge/BleClient.kt` — scan, GATT connect, notifications, JSON text
- `app/src/main/AndroidManifest.xml` — BLE permissions (Android 12+ and older)

## Build

Android Studio 2026.2.3 is installed at
`C:\Program Files\Android\Android Studio`. To open the project, start Android
Studio and open this folder (`BuffyAndroidApp`). Then let Gradle sync and press
Run on a phone or tablet with Android 5.0+ and BLE.

Gradle wrapper files are included (`gradlew`, `gradlew.bat`, `gradle/wrapper/`,
Gradle 8.9). On Windows with JDK 17 set, run from this folder:

```
gradlew.bat assembleDebug
```

The wrapper downloads Gradle 8.9 on the first run. The app code was not changed
when the wrapper was added, so the 0.4.4 APK below was not rebuilt.

**Debug APK built 2027-01-01 (BUILD SUCCESSFUL):**
`app/build/outputs/apk/debug/app-debug.apk` (version **0.5.0**, versionCode 9, package
`com.buffy.bridge`, **minSdk 21**, targetSdk 34, v1+v2 signed, 836,905 bytes).
Built on this PC with JDK 17 at `C:Androidjdk17jdk-17.0.21.1+2`,
Android SDK at `C:AndroidSdk`, and Gradle 8.9 wrapper.

Tested: phone with 0.4.2 sees live data, pairs with code `222333`, and turns
Wi-Fi ON/OFF. Old Android 5.1.1 tablet with 0.4.4: user says "looks good for a
1st test". Web Turn Wi-Fi OFF button and `/settings` pair-code change are not
tested yet.

Version history (newest first):

Version 0.2.0: main page is graphical (battery icon, voltage bar, tile cards);
the long raw JSON text moved to a separate Status page.
Version 0.3.0: Wi-Fi control card on the main page (Wi-Fi ON/OFF + Pair button),
phone pairing with the bridge passkey, `wifiOn` shown from the status value.
Needs the firmware with BLE control (2026-12-31 Wi-Fi build).
Version 0.4.4: minSdk 21 (Android 5.0), because the older tablet is Android
5.1.1 (API 22). Android 5.x uses the 3-argument `connectGatt` (the 4-argument
TRANSPORT_LE call needs API 23), skips runtime permission requests (manifest
permissions are granted at install on 5.x), and checks Location only on
Android 6-11. APK = 835,679 bytes.
Version 0.4.3: minSdk lowered from 26 (Android 8.0) to 23 (Android 6.0) and
debug signing forces v1 + v2 signatures, so older tablets (Android 6 or 7) do
not show "problem parsing package". APK = 835,628 bytes.
Version 0.4.2: BLE request queue (Android allows only one GATT request at a
 time; before, 4 subscribe + 4 read requests were sent together, so data never
 arrived and the app stayed on "Waiting for data"). Pairing now starts by itself
 after connect (system code prompt), and the Pair button retries it. If no
 popup shows, pair `Buffy-Bridge-32E` in phone Bluetooth settings with code
 `222333`.
Version 0.4.1: scan fix. Scan now looks for all BLE devices and matches the
name `Buffy-Bridge-32E` (the service-UUID filter failed on some phones). Status
line is bold and larger, the button shows "Scanning...", a Toast shows errors,
scan stops after 15 s with a "not found" message, and Android 11 and older check
that Location (GPS) is on. Needs the new firmware flashed for Pair / Wi-Fi.
Version 0.4.0: landscape/tablet rotation supported (activities handle the
rotation themselves, so the BLE connection stays open). New **Settings** button
on the main page opens the app settings page: normal range (Low/High) for house
battery charge %, house battery volts, and 12 V chassis battery volts, saved on
the phone. Out-of-range values turn red; no data turns gray. Defaults: SOC
20-100 %, house 44-60 V, 12 V chassis 11.8-14.8 V.

It was built from the command line on this PC with:

- JDK 17: `D:\Android\jdk17\jdk-17.0.21.1+2`
- Android SDK: `D:\Android\Sdk` (cmdline-tools, platform-tools, platforms;android-34, build-tools;34.0.0)
- Gradle 8.9: `D:\Android\gradle\gradle-8.9`

```
cd D:\Users\temp\Documents\Arduino\AirtronicControl\BuffyAndroidApp
set JAVA_HOME=D:\Android\jdk17\jdk-17.0.21.1+2
set ANDROID_HOME=D:\Android\Sdk
set GRADLE_USER_HOME=D:\Android\gradle-home
D:\Android\gradle\gradle-8.9\bin\gradle assembleDebug
```

`local.properties` holds `sdk.dir=D:/Android/Sdk` (not committed).

## Use

1. Power the ESP32-32E board with the BLE firmware flashed.
2. Open the app, allow Nearby devices / Bluetooth permissions.
3. Tap **Scan and connect**.
4. Main page: house battery charge icon and %. Under it: house volts/amps, BMS charger, charger, inverter. Then the 12 V chassis battery value and bar, then temperatures (bridge ambient, room, setpoint), then the Wi-Fi control card. The 250K CAN STATS card has a Send stats button showing ON/OFF; it asks the paired bridge to turn 250k receive on/off when the bridge is not LIVE. The state is saved in the bridge NVS.
5. Pairing starts by itself after connect. Type the 6-digit BLE pair code from the bridge `/settings` page (default `222333`). If no code box shows, tap **Pair**, or pair `Buffy-Bridge-32E` in phone Bluetooth settings with the same code.
6. After pairing, the **Wi-Fi ON** and **Wi-Fi OFF** buttons unlock. Tap **Wi-Fi OFF** to turn the bridge access point and web page off (saved). Tap **Wi-Fi ON** to bring them back.
7. Tap **Settings** for the red-range limits (house SOC %, house volts, 12 V chassis volts). Out-of-range values turn red, no data turns gray.
8. Tap **Status** for the full raw data of all 4 characteristics. Tap **Back** to return.
