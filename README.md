DansServerHost

A portable, pocket-sized offline Wi-Fi captive portal, microSD HTML5 & TurboWarp game server, real-time WebSocket (/ws) cloud-variable multiplayer hub, and EaglercraftX LAN relay built for the LilyGO T-Embed CC1101 (ESP32-S3) and M5 Launcher.

Features

• Automatic Wi-Fi Captive Portal (192.168.4.1): Broadcasts an open local Wi-Fi access point with wildcard DNS redirection so phones, tablets, laptops, and Chromebooks automatically pop up the game portal upon connecting.
• High-Speed SD Card Web Server (http://192.168.4.1): Serves offline single-file HTML5 and TurboWarp-packaged games directly from a FAT32 microSD card, including automatic .html.gz gzip compression support for fast loading.
• Real-Time /ws Cloud Variable Multiplayer: Built-in WebSocket multiplayer server (ws://192.168.4.1/ws) supporting TurboWarp cloud variables and custom WebSocket-enabled games across all devices including managed school Chromebooks.
• EaglercraftX LAN Signaling Relay (ws://192.168.4.1/relay): Built-in offline implementation of the EaglercraftX 0x00–0x06 signaling protocol with 5-character room codes, live status on the T-Embed CC1101 TFT screen, and 0x10 binary passthrough.

Hardware Requirements

• Board: LilyGO T-Embed CC1101 (ESP32-S3R8, 16 MB Flash, 8 MB OPI PSRAM, 170x320 ST7789 TFT + Rotary Encoder)
• Storage: FAT32-formatted microSD card (CS = GPIO 13, POWER_ON = GPIO 15)

Installation


Option 1: M5 Launcher (Recommended — No PC Required)

1. Download the pre-compiled DansServerHost.bin from the Releases page.
2. Copy DansServerHost.bin onto your microSD card.
3. Boot M5 Launcher on your LilyGO T-Embed CC1101, select DansServerHost.bin, and install.

Option 2: Build From Source (PlatformIO)

1. Clone this repository and open it in VS Code with PlatformIO.
2. Connect your LilyGO T-Embed CC1101 via USB-C and click Build (✓) / Upload (→).

SD Card Folder Structure

Format your microSD card as FAT32 and place your offline HTML5 / TurboWarp games inside /games (sample games are included in the games/ folder of this repository):
Show Code
Download diagram SVG
Tip: Gzipping large single-file games (e.g., EaglercraftX_1.8_u53_Offline_Signed.html.gz) reduces file size by ~70% and speeds up loading over Wi-Fi ~4x.

EaglercraftX Multiplayer Compatibility


Mode	Unmanaged Devices (PC / Mac / Android / Personal Chromebook)	Managed School Chromebooks
Single-Player
	Works out of the box	Works out of the box
Shared Worlds (ws://192.168.4.1/relay)
	Works out of the box (native WebRTC + /relay)	Blocked by Chrome Enterprise local WebRTC policy
Dedicated Server (Multiplayer -> Add Server)
	Works (ws://192.168.4.x:8081 via laptop host)	Works (uses standard TCP WebSockets)


Experimental & Help Wanted

• experimental/: Contains an experimental <script> WebRTC-to-WebSocket (0x10) shim exploring WebSocket-tunneled Shared Worlds for managed Chromebooks.
• Contributions Welcome: The ESP32 /relay firmware already supports full 0x00–0x06 signaling plus 0x10 binary passthrough. PRs from EaglercraftX / TeaVM developers adding a native WebSocket LAN transport option are warmly welcomed! 



