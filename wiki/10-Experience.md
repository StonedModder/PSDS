---
title: "Screens and controls"
tier: proposal
status: open
sources:
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md"
updated: 2026-12-15
tags: [ps5, design]
---

# Screens and controls

**Target flow** · One desktop build. One PS5 tile per game. No computer during play.

## Desktop

| Screen | Visible choices |
| --- | --- |
| Library | Add game · Search · Favorites |
| Game | Build · Update · Add-ons · Mods · Saves |
| Build | Choose folder · Build · Cancel |
| Progress | Preparing · Building · Checking · Cancel |
| Result | Open folder · Send to PS5 |
| Transfer | Select PS5 · Send · Cancel |
| Settings | Language · Appearance · Sound · Updates · About |

Choose a file once. Read the title and art. Offer matching extras, never a mandatory tour. Keep the last destination. Ask for missing files only when needed. Offer **Send to PS5** only when a tested receiver is available. Never require a typed address. Keep logs behind **Details**.

## PS5

Start on the game, not another library. Pause with **Options**. Show controller prompts for the device in use. Keep **Resume** focused.

| Screen | Visible choices |
| --- | --- |
| Pause | Resume · Screens · Controls · Sound · Saves · Settings · Quit |
| Screens | TV · GamePad · Swap · Filter |
| GamePad | Connect · Test · Disconnect |
| Lost connection | Use TV · Reconnect |
| Saves | Back up · Restore |
| Quit | Quit without saving? · Cancel · Quit |

**Connect a GamePad**

1. Connect both devices to the same network.
2. On the GamePad, open the Homebrew Menu and press **−**.
3. On the PS5, choose **Connect**.

These are proposed screens. The existing menu already opens Stream with **−**.[9] Don’t ask players to install a second app on a prepared GamePad. Keep setup help out of the normal start path.

## Controls

| Action | DualSense default | GamePad default |
| --- | --- | --- |
| A / B / X / Y | Circle / Cross / Triangle / Square | A / B / X / Y |
| Direction / Circle Pad / C Stick | D-pad / left stick / right stick | Same positions |
| L / R / ZL / ZR | L1 / R1 / L2 / R2 | L / R / ZL / ZR |
| Start / Select | Options tap / touchpad click | + / − |
| Pause | Hold Options | Left stick click |
| Touch | Touchpad or right stick and R3 | Touch the lower screen |

In the PS5 menus, Cross confirms and Circle goes back. In games, offer face-button remapping. Delay Start until release; a hold opens Pause without sending Start. Reserve PS and HOME for their own systems. Offer a separate pointer mode when the right stick belongs to the game. Let players remap pointer press or microphone input rather than firing both.

## Copy checks

| Situation | Message | Action |
| --- | --- | --- |
| No game | Choose a game. | Browse |
| Bad update | This update is for another game. | Choose update |
| Unsupported input | This file isn’t supported. | Choose file |
| No space | Not enough space. | Change folder |
| No pad | GamePad not found. | Try again · Use TV |
| Save busy | Game is saving. | Wait |
| Restore | Replace this save? | Cancel · Restore |
| Transfer stopped | Transfer stopped. | Retry · Cancel |

Use one verb per action. Keep help optional. No code names, protocol terms, build logs, task numbers, slogans, descriptions under buttons, or developer counters by default. Apply the same rule to setup, updater, installer, error dialogs and notifications. Hide unfinished controls. Test long translations, text size, contrast, color-independent status, keyboard-only use, controller-only use and reconnect focus.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Wii U GamePad](30-GamePad.md) · [[30-GamePad]]<br>
[Desktop builder](20-Builder.md) · [[20-Builder]]

## Sources

[9] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md
