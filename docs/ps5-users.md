# PS5 users

Each PS5 user has their own Playden. Switch to another user on the PS5, open Playden, and it is theirs.

| Each PS5 user's own | Shared by everybody on the console |
| --- | --- |
| Steam, GOG, Epic and publisher sign-ins | Installed games and downloads |
| Settings, collections and play history | Each game's PS5 title and its Game settings |
| Saves (see below) | Presets, templates and the recipes games use |
| Paired browsers, the community recipes identity and votes | Artwork, logs, the runtime kit |

The first PS5 user keeps everything where it was, in `/data/playden/user/`. Everybody else has a folder of their own in
`/data/playden/user/ps5-users/<user ID>/`.

## The first start after the update

Playden can't know which PS5 user set it up, so it asks: **Use the existing accounts for (PS5 user)?** It
names the Steam account that was signed in last. **Yes, use them** keeps them for the user at the console. **No, start
fresh** leaves them for their owner, who is asked when they open Playden. If the wrong user took them, delete
`/data/playden/user/ps5-owner.v1` over FTP while Playden is closed: the next start asks again.

## Switching PS5 users while Playden runs

Playden covers its screen and opens again as the new user's. A download that ran stops there; it goes on, or can be
resumed from Downloads, once Playden runs with an account that has the game. While Playden is only in the background, nothing
happens until somebody opens it.

## Saves

Saves are in Playden's data, not in the PS5's saved data, so PS5 users who come and go leave none behind there.

- **Steam games:** kept per Steam account, whoever plays. Two PS5 users with the same Steam account share its saves.
- **GOG, Epic, EA and imported games:** kept per PS5 user. The saves from before are the first user's. A game that saves
  in its own folder instead of the Windows user folders has one set of saves for everybody.

The saves of whoever isn't playing wait in `/data/playden-games/.playden-saves/<game>/accounts/`.

## Starting a game from the Home screen

A game's tile starts it with the saves and the accounts of the PS5 user it is set up for. Playden sets every game up for
you when you open it. When somebody else used Playden last, starting your game from its tile closes it at once and opens
Playden, which puts your saves and account in place and then starts the game.

Somebody who isn't signed in to Steam is asked to sign in first; a Steam game they picked starts once they are, up to 15
minutes later, or not at all after **Not now**. An account that doesn't have the game is told so. Two PS5 users with the
same Steam account go through Playden too, and play the same saves.

A small program, `home-guard.elf` ([tools/home-guard](../tools/home-guard)), does that: Playden sends it to the payload
loader when it starts, and it runs until the console restarts. Its log is `/data/playden/logs/home-guard.log`.

After a console restart that program doesn't run until somebody opens Playden. A game set up with the runtime kit's
"title user" check looks for itself, before it reads any saves: when somebody else is playing it closes, and Playden
opens as above. A game made with an older version of the runtime kit has no such check until it is updated to the new
runtime kit, and starts the way it was last set up. So does one whose player the console doesn't name.
