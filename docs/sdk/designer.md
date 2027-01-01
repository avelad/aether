# Aether Designer

A page on your computer that makes simple apps without writing code: you put the
components on a screen, say what they do, and it writes the app.

```bash
npm run designer
```

It opens in the browser, and only your computer can reach it. Trying an app needs
the simulator, which `./sim/run.sh` builds the first time.

## What it makes

A new app starts as a counter. From there it can have:

| | |
| --- | --- |
| Screens | One to five. A button opens one that comes after its own, and *Back* returns |
| Components | A figure, a text, a [button](../components/button.md), a [switch](../components/switch.md) and a [slider](../components/slider.md) |
| Data | Whole numbers from 0 to 999999, and yes or no. They are [kept on the card](storage.md) |
| A button | Adds 1, takes 1 away, sets to 0 or opens a screen, and can ask first |
| Notices | A [notification](sound-notifications.md) when a number gets to another |
| Languages | The [six of Aether](languages.md). What is missing is read in English |

You choose what there is and its order. The sizes, the margins and the arrangement
sideways are not yours to set: they come from the [design guide](../design/README.md).
That is also why a screen has three buttons at most, which is what fits sideways.

For lists, fields, radios, the internet, sound or drawings, [write the app](first-app.md).

## Trying it

*Use*, over the preview, makes its buttons work. The preview is a drawing: in *Try it*,
the simulator runs the real code, in a window or for a picture of the first screen both
ways.

To put it on a board, follow [Your first app](first-app.md#6-put-it-on-a-board) with the
app's folder.

## The files

Everything is saved as you work, in `apps/<id>/`: the design in `design.json`, and beside
it an app like any other, with its manifest, its icon, its code and its texts. A design
with something wrong is kept too, and the app stays as it was until it is put right.

The app can outgrow the designer. Once its code or its texts are edited by hand, the
designer does not open it again, because it would undo those changes. Go on with an
editor and [Structure of an app](structure.md).

To share it, [publish it](publish.md) like any other app.
