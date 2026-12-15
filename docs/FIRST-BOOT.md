# First boot on the laptop

Draft by Claude; Max edits. Written 9 December 2026, for the day the USB stick arrives.

The checklist for [ROADMAP.md](ROADMAP.md), M4: booting the MSI Prestige 14 AI Studio from the USB stick for the first time. Do the steps in order. Each one depends on the one before, and a failure is much easier to understand when only one new thing changed.

Nothing here writes to the laptop's own disk. The stick is a separate computer: pull it out, restart, and Windows is exactly as it was.

## Before the stick is in the laptop

1. **Write down the BitLocker recovery key.** Get it from account.microsoft.com/devices/recoverykey on another device (a phone is fine). Changing firmware settings, especially Secure Boot, can make Windows ask for it on the next start. Without the key, Windows and everything on it is locked. Do not change any firmware setting until you have it.
2. **Rebuild and test the image.** In WSL: `distro/usb.sh build`, then `distro/usb.sh test`, and look at the three screenshots in `output/usb/test/` (login screen, desktop, `nmcli` in a terminal).
3. **Write the image to the stick** from Windows with Rufus or balenaEtcher, choosing "DD image" if asked. The image is at `\\wsl$\Ubuntu\home\<you>\PerkinsOS\output\usb\perkinsos-usb.img`. Everything on the stick is erased.

## Boot it

4. **Use the one-time boot menu, not the firmware settings.** Shut the laptop down fully (Shift+click Shut down, so Windows does not half-hibernate), put the stick in, switch on and press F11 repeatedly: on MSI laptops that is the boot menu (Del opens the full settings). Pick the USB stick. This changes no settings, so BitLocker has nothing to complain about.
5. **If it refuses with a Secure Boot error:** Ubuntu's boot loader is signed by Microsoft's "third-party" key, which some laptops do not trust by default. In the firmware settings (Del), look for an option like "Allow Microsoft 3rd Party UEFI CA" and turn it on. Turning Secure Boot off also works but is the bigger change. Either may trigger the BitLocker question on the next Windows start (step 1).
6. **The login screen should appear.** User `max`, password `perkinsos`. If the screen stays black or frozen, go to "When it goes wrong" below.

## Check it works, in this order

Write down what happens at each step, even when it works.

7. **Screen.** The cockpit draws, at the panel's full resolution. Expect everything to be very small: there is no screen scaling yet (M2). That is not a bug to fix today.
8. **Keyboard.** Open a terminal (Alt+Enter). Type some letters, check symbols like `@`, `"` and `\` come out right, and that held keys repeat.
9. **Change the password now:** `passwd`. Everyone who has read this repo knows the current one.
10. **Touchpad.** Moving, clicking, two-finger scrolling. Tap-to-click is probably off. Note it rather than fix it.
11. **Wifi.**
    - `nmcli radio` should say wifi is enabled. If it does not, `rfkill list` shows whether it is switched off, by a key or in software.
    - `nmcli device wifi list` should list networks.
    - `nmcli device wifi connect "<name>" --ask` joins one. Lodge or hotel wifi with a sign-in page then needs Firefox.
12. **Firefox loads a page.** This, with the cockpit and wifi, is the M4 "done when".
13. **Everything else, just noting it:** brightness and volume keys, sound, battery, lid, an external monitor.

## Bring the results back

14. **Run `perkinsos-report`.** It writes `~/perkinsos-report.txt`: graphics, input, wifi, sound, failed services, kernel errors and the last desktop logs. Network and hardware addresses are masked and wifi names left out, but read it before sharing it.
15. **Get it off the stick.** Windows cannot read the stick's Linux partition. Once wifi works, the easiest way is to send it to yourself from Firefox. Without wifi, take phone photos of the parts that look wrong.
16. **Shut down from the launcher**, pull the stick out, and start Windows.

## Updating it later

No need to write the stick again. In a terminal on the stick, with the network up: `perkinsos-update`. It follows the branch `main`; `perkinsos-update --rollback` goes back one version. Ubuntu updates itself separately.

A stick written before 15 Dec 2026 does not have the command yet. Once:

```sh
git clone https://github.com/Maxcmperkins/PerkinsOS.git new
new/distro/perkinsos-update
```

("new", because the stick already has an older copy in `~/PerkinsOS`.) If it says it could not get the lock `/var/lib/dpkg/lock-frontend`, Ubuntu is installing its own updates: wait ten minutes and run it again.

## When it goes wrong

- **Black screen, or the desktop crashes straight away:** press Ctrl+Alt+F3 for a text login. Log in, then run `perkinsos-report` and look at `~/.local/state/perkinsos-desktop.log`. After three quick crashes `perkinsos-start` goes back to the login screen by itself.
- **Nothing at all after picking the stick, not even text:** the firmware or boot loader stopped before Linux started. Photograph the screen. Try another USB port. Check step 5.
- **Stuck with no way out:** hold the power button for ten seconds, pull the stick out, and start again. Windows is untouched.
- **Windows asks for the BitLocker recovery key:** type the key from step 1. That is expected after changing firmware settings, and it is a one-off.
