# Set up a display from a Windows PC

You need the display, a USB-A to USB-C cable that carries data (not just power), and a PC that's online.

## 1. Download the setup program

This page is on GitHub, where the project's code and finished downloads live. You don't need an account.

1. Open the [latest release](https://github.com/shemunkee/trailer-display-cyd/releases/latest). A release is a finished version, with a list of what changed.
2. Under **Assets**, click **Display-Setup-Windows.exe**. The other files are for the displays themselves, so leave them.

## 2. Open it

1. Double-click the downloaded file. There's nothing to install.
2. Windows may say **Windows protected your PC**, because the program isn't registered with Microsoft. If you downloaded it from the link above, click **More info**, then **Run anyway**.
3. A small text window opens, then a page in your browser. Keep the text window open while you use the page.

The page looks like a website, but it runs on your PC and only your PC can open it.

## 3. Set up the display

1. **Display:** plug it in and wait until it's found. Press **Next**.
2. **Config:** press **Browse for a file** if you were given a config file. Otherwise choose **Make a new one** and fill it in. Use **Test VRM login** and **Test SwitchBot** to check those details. Press **Next**.
3. **Set up:** press the button and leave the display plugged in, about 3 minutes.

Press **Quit** when you're done. To update or change a display later, open the program again and do the same. If a newer version of the program is out, a box at the top of the page says so: press **Download it**, then **Quit**, and open the file you downloaded. Your saved configs stay. (Version 1.0.8 of the program doesn't check this, so download the newest one from the link above.)

## If something's wrong

| What you see | Try this |
|---|---|
| The display isn't found | Try another cable and USB port. If it still isn't found, install the CH340 USB driver, which lets Windows talk to the board. |
| The picture is blank or garbled | Press **It's blank or garbled**. There are two screen types, and it installs the other one. |
| It fails partway | Close anything else using the display, plug it in again and repeat. |

## Your details

* The config file holds passwords. Never upload it to GitHub, and only send it privately.
* It's kept on your PC, in the `.config\trailer-display` folder inside your user folder, and copied to the display over the cable.
* The program asks GitHub for the latest version and downloads the display's software from there, and sends no details with that. The two test buttons send the VRM token to Victron, and the SwitchBot token to SwitchBot, only when you press them.

The program includes [esptool](https://github.com/espressif/esptool) by Espressif, unchanged, under the GPL version 2 or later. Its source is at that link.
