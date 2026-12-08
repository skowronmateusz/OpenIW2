# Multiplayer

How to start, join and run multiplayer games in OpenIW2, and what it adds to the original. For a server without a
window, see [dedicated-server.md](dedicated-server.md). Evidence and rules behind each behavior are in
[`spec/`](spec) (`mp*.md`, `net.md`).

**Multiplayer** in the main menu switches to the multiplayer menus. During a single-player game the confirmation also
warns that the current progress will be lost: **Yes** ends the game and switches, **No** keeps playing.

All five gametypes (Deathmatch, Team Deathmatch, Search and Destroy, Capture the Flag, Headquarters) run on all 15 maps,
with the killcam, the scoreboard, quick messages and the spectator views of the original. A server has up to 64 player
slots, as in the original.

## Starting and joining

- **Start new server**: choose the gametype and the map, and the usual limits. **Dedicated** (LAN or Internet, the same
  here) closes the game window and opens a server console window; see
  [Dedicated server from the menu](dedicated-server.md#dedicated-server-from-the-menu).
- **Join game** lists servers on your local network and joins the one you pick. To join another server, add it to
  **Favorites** by IP address or DNS name (the default port is 28960).
- A listen server uses UDP port 28960, or the next free one up to 28969. The server list on other computers looks at
  28960 to 28963.
- If the macOS firewall asks whether OpenIW2 may accept incoming connections, choose **Allow**. After **Deny**, others
  cannot see your server. To fix it, check Firewall options in System Settings and start a server again.
- A server on Wi-Fi may make other players stand still and then jump; see
  [Wi-Fi and AWDL](dedicated-server.md#wi-fi-and-awdl). Run the server on a cable and turn off AirDrop and Handoff while
  you play.

There is no CD key check, no PunkBuster and no Activision master server, so servers are found on the local network or by
address. Voice chat and mods are not available.

## Same version only

A server admits only players with the same OpenIW2 version, because the network protocol of OpenIW2 changes between
releases. Anyone else gets a message naming both versions and cannot join. The original 1.3 game is refused the same
way, since it sends no OpenIW2 version. `sv_allowAnyVersion 1` turns the check off, for development with mixed builds.

## Bots

The original's test clients stand still. OpenIW2 has real bots: they walk the map on a navigation graph that is generated
for each map, play the objective of the gametype, see and hear like a player at a screen, aim like a hand on a mouse, take
cover, pick up weapons, throw grenades and smoke, and use the mounted machine guns.

- **Bots & weapons** page of Start new server: up to 31 bots, their skill (Easy, Medium, Hard, Veteran), and which weapon
  classes are allowed (rifles, bolt-action rifles, submachine guns, sniper rifles, automatic rifles, shotgun, grenades).
- **Battle chatter**: bots speak in their nation's voices: they warn of grenades, call "frag out", "reloading" and
  "cover me", confirm kills and report a man down. The cvar `bot_chatter` sets it: 0 is silent, 1 (default) the bots
  report about themselves, 2 adds enemy call-outs with a compass direction.
- Bots count against the player slots, never vote and are not counted in votes.

More: [dedicated-server.md](dedicated-server.md#bots) (skill table, the graph cache, weapon classes) and
[spec/mp-bots.md](spec/mp-bots.md).

## Chat history

While the chat field is open (`T` for everyone, `Y` for the team), a panel above it shows the last chat lines of the
session; PgUp / PgDn and the mouse wheel scroll it. The history is kept across map changes on the same server. Set the
cvar `iw2_chatHistory` to 0 to turn it off. Spec: [spec/mp-chat.md](spec/mp-chat.md).

## Voting

Esc > **Call vote** (when the server allows it) offers restart map, next map, change map, change gametype and map, and
kick player, as in the original. OpenIW2 adds votes for the number of bots (0 to 30) and their skill, and for the
allowed weapon classes (five presets, or one class on or off). A vote lasts 30 seconds; `F1` votes yes, `F2` no, and the
vote with its counts is shown on the left of the screen. Spectators do not vote; bots never vote and are not counted,
so the players decide among themselves. The server setting is **Allow voting** on the create-server screen
(`g_allowVote`). The rules are in [dedicated-server.md](dedicated-server.md#voting) and
[spec/mp-vote.md](spec/mp-vote.md).
