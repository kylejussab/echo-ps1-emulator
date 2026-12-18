# Echo Privacy Policy

Last updated: December 2026

Echo is a free PlayStation emulator for macOS. It has no ads, no in-app purchases and no paid features.

**In short:** Echo collects no personal data. It has no accounts of its own, no analytics, no telemetry, no crash reporting and no advertising, and neither Echo nor its developer runs any servers. Everything Echo remembers stays on your computer. The only time Echo talks to anyone is when you choose to sign in to RetroAchievements, and then it talks to RetroAchievements and nobody else.

## What Echo stores on your computer

Echo keeps its files in its own folder, `~/Library/Application Support/Echo/`. None of it is sent to the developer, and Echo never uploads your games.

| What | What it holds |
| --- | --- |
| Settings | Echo's preferences, for example the folder your games are in. While you are signed in to RetroAchievements this also holds your RetroAchievements username and login token (see below). |
| Play history | Which games you have played in Echo and for how long. It is shown on Echo's dashboard and never sent anywhere. |
| Memory cards | Your saved game data, as standard memory card files. |
| Trophy lists | For each RetroAchievements account you have signed in with, in `trophies/<your username>/`: the achievements of each game, which ones you have earned and when. These files are signed, so Echo can tell if one was edited. |
| Waiting unlocks | If you earn an achievement while RetroAchievements can't be reached, Echo keeps it in the same folder until it can be delivered. |
| Pictures | Achievement badge pictures downloaded from RetroAchievements, kept so they don't have to be downloaded again. |

Echo does not store your RetroAchievements password, and it does not copy your game discs.

## RetroAchievements

Signing in to RetroAchievements is optional. If you do, Echo sends the following to RetroAchievements, over an encrypted (HTTPS) connection:

- Your username and login token, so RetroAchievements knows who you are.
- Echo's name and version, your macOS version and the version of the RetroAchievements library Echo uses. Every request carries these.
- A hash (a short fingerprint) of the disc when you start a game, so RetroAchievements can tell which game it is. The contents of the disc are not sent.
- The achievements you unlock and when, whether you were playing in casual or hardcore mode, and any leaderboard scores you submit.
- What you are doing in the game (RetroAchievements calls this rich presence, for example the level you are on) and periodic signals that you are still playing while a game runs.
- Requests for your progress. When you sign in, Echo asks RetroAchievements which achievements you have unlocked in each game, including games you have not played in Echo, so it can build your trophy lists.

RetroAchievements also sees your IP address, as any server does. Echo downloads achievement badge pictures from RetroAchievements' servers as well.

What RetroAchievements does with this information is covered by its own privacy policy, in the Privacy Policy section at <https://retroachievements.org/terms>.

### Your password and login token

Your password is used once, to ask RetroAchievements for a login token. Echo does not keep it. The token is saved in Echo's preferences file on your computer, in plain text, so that you stay signed in. Anyone who can read your files could read the token. Signing out removes your username and token from Echo.

### Signing in from your phone

To let you type on your phone, Echo can show a QR code. It opens a sign-in page that Echo itself serves from your computer to your local network. The page's address starts with `http://`, so the connection between your phone and your computer is not encrypted: only use it on a network you trust. The page can only be reached from your local network with the one-time key in the code, and only while Echo's sign-in screen is open. What you type goes from your phone to your computer, and Echo then sends it to RetroAchievements over HTTPS.

## Other connections

Echo makes no network connections other than the ones described above, and none at all if you do not sign in to RetroAchievements.

## Third parties

The only third party Echo talks to is RetroAchievements, and only if you sign in. Echo uses no analytics, advertising or social login services, and does not sell or share information about you, because it does not have any.

## How long data is kept and how to remove it

- **On your computer,** Echo's files stay until you remove them. Signing out removes your username and login token. Trophy lists and waiting unlocks stay in their folder, so they are there when you sign back in. To remove everything, delete Echo's folder, `~/Library/Application Support/Echo/`. Waiting unlocks are also removed once they have been delivered. The developer holds no copy of any of it.
- **At RetroAchievements,** how long your data is kept, and how to manage or delete your account, is set out in RetroAchievements' own policy and on retroachievements.org.

## Where data is stored

Only on your own computer. Neither Echo nor its developer runs servers, so there are no Echo server locations. The servers Echo connects to when you sign in belong to RetroAchievements: where they are and how they handle data is in their policy, linked above.

## Your rights, including under the GDPR

Echo collects no personal data and has no telemetry, so the developer holds no personal data about you to access, correct or delete. Everything Echo stores is in your own folder, under your control. For data held by RetroAchievements, including the rights you have over it, contact RetroAchievements.

## Children

Echo does not collect personal data from anyone, including children.

## Changes

If Echo's behavior changes in a way that affects this policy, this page is updated, with its date, before the release that contains the change.

## Contact

Questions about this policy: kylejussab@gmail.com
