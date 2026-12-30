# Maps

**Included with Aether**

**Needs:** microSD

**Optional:** GPS · Internet

A map that works without a network. It reads its tiles from the microSD,
downloads the ones that are missing when it can, and draws on top everything
else the device knows: aircraft, Meshtastic nodes, waypoints and your position.

![Maps in portrait](../images/apps/maps-portrait.png)
![Maps in landscape](../images/apps/maps-landscape.png)

## What it does

- Pinch to zoom without steps, drag to move, and find yourself with one button.
- Downloads the tiles you look at and keeps them on the card. The source, the
  cache and how much to download ahead are in **Settings › Maps**.
- Shows layers you switch on and off: [air traffic](TRAFFIC.md),
  [Meshtastic](MESHTASTIC.md) nodes, waypoints and the points other apps share,
  such as [APRS](APRS.md) stations.
- Opens a card for whatever you tap, with a way to its details and back to the
  same view.
- Creates a Meshtastic waypoint with a long press on an empty spot.
- Measures with two rulers, in metric and imperial units.

## Good to know

- No routes, no place search and no vector maps.
- Downloaded tiles must be JPEG. PNG tiles are read from the card, but not
  downloaded.
- Without GPS the map works, but cannot centre on you; it says so and offers to
  switch GPS on.

## How it works

Status: [Phases 3–4](../ROADMAP.md#phase-3--gnss-and-offline-maps).

### Tiles

- Tiles are `{z}/{x}/{y}` JPEG or PNG files. Reading and decoding run on the
  shared background worker, with the P4's hardware codec for baseline JPEG.
  An LRU cache keeps the decoded tiles and protects the visible ones.
- Reads start nearest the centre, and each tile is looked up on the card once:
  a read that finds nothing asks for the download at that moment. A `{z}/{x}`
  directory that is absent marks its whole column absent.
- While the map is open the downloader decodes each tile it saves and hands the
  pixels over, so a download is never read back from the card. Finished tiles
  repaint in batches of 80 ms.
- Four downloads run at once from the default source (Wadamesh) and two from
  any other, each on a connection kept alive, with 50 ms between requests. A
  connection idle for 15 s is closed, before TCP keepalive (about 20 s) aborts
  it on a link that stopped answering.
- PNG downloads are refused: there is no hardware PNG decoder.
- OpenStreetMap's attribution is on screen whenever its tiles are.

### Zoom

Tiles exist at whole levels. A level is drawn from 0.78x to 1.66x; beyond that
the next level takes over, with its parent scaled underneath any tile still
loading. Past 1.375x the next level's tiles are read ahead, centre first. The
switch has a margin either way, so trembling fingers do not reload tiles.

Any scale other than 1:1 is composed off the UI task by the PPA into one
full-screen picture, on a 1/16 grid. If a picture is more than a second late,
the map draws LVGL's scaled tiles, overlapped by 2 px, until the compositor
finishes one again. Two fingers never pan, tap or long-press.

### Markers and cards

- An aircraft's silhouette is its reported type, and its colour the source or,
  for ADS-B, the altitude band. A ring marks one that is not classified.
- A touch within 44 px of several markers offers a list to choose from. All
  2,048 nodes can be touched.
- A selection hidden by its own card moves the camera once; received
  coordinates never change.
- Ordinary nodes older than 30 days are left out; favourites and people you
  have written to stay. An unknown height, speed or signal is shown as missing,
  never as zero.
- A detail opened from the map returns to the same position, zoom, selection
  and layers. The view is kept in memory, so a restart begins at the GPS fix.
- The points of a card app are what it last knew; the layer's row says how many
  and how old ([EXTERNAL-APPS §12](EXTERNAL-APPS.md)).
