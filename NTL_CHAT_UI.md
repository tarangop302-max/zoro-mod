# NTL team chat UI update

## TEAM CHAT box
- **Resize**: drag the grip in the bottom-right corner. **Move**: drag the header.
  Both save automatically. Text, buttons and padding all scale with the box.
- **Opacity slider** at the top of the box. Default 20 %. Only the backgrounds fade;
  text keeps a soft shadow so it stays readable.
- **SOS** + the four **quick message** buttons sit at the top of the box.
  SOS shows a countdown while active, sends an "SOS! I need help!" line and sets
  `sos=true` on the NTL feed. A teammate's SOS shows a red banner + beep.
  Quick messages are the same slots as before (`quick_msgs.txt`); edit them in
  TEAM CHAT settings > Chat.
- **NEW MESSAGES** line (Discord style) is drawn above the first unread message when you
  open or scroll back; a "v N new messages" bar jumps to the bottom.
- **Minimized**: pulsing red dot + unread count on the pill (turns red for SOS).
  The pill can be dragged; tap to open.
- Options button (sliders icon): font picker, text size, players box on/off,
  stats toggle, move/resize players box, reset layout.

## PLAYERS box
- Invisible: only names are drawn. Sits just under the leaderboard, same width and text
  size, scrolls when the team is big.
- **Stats** toggle (chat Options or TEAM CHAT settings > Players): score, rank, ping (ms),
  and FPS for yourself.
- Move/resize: "Move / resize players box" > drag the box, drag the corner, DONE.
  RESET snaps it back under the leaderboard. Text size follows the box width.
- The old JSR "Teammates" list under the leaderboard hides while this box shows.

## Sounds (from the NTL extension)
The three NTL extension sounds are bundled (`app/res/sounds/ntl_{sos,beep,chat}.mp3`,
copied into the APK by the CI workflow, played with a SoundPool):
- **SOS beep** (default ON): a teammate's SOS flag turns on (checked per player, never for you).
- **New player beep** (default OFF): someone joins the team.
- **Chat beep** (default OFF): an incoming chat message.
- **SOS posts "Help me!"** (default ON): same chat line the extension sends.
Toggle them in the chat Options view (SOUNDS) or TEAM CHAT settings > Chat > Sounds.
Turning one on plays a preview. The first load after connecting stays silent.

## Fonts
Classic, Mono (built in) + Inter, Poppins, Nunito, Rajdhani, Chakra Petch
(`app/res/fonts/ntl_*.ttf`, SIL OFL, see `OFL-ntl-fonts.txt`). One font applies to both boxes.

## Files changed
`game/ntl_team.c/.h`, `game/ntl_fonts.h` (new), `game/user_settings.c/.h` (v2.39 fields,
old saves still load), `game/global_chat.c/.h` (quick-message / SOS accessors),
`game/ui_overlay.c/.h` (leaderboard rect), `user.h`, `imgui_setup*.c`, new fonts.
