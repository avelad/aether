# Touch

A fingertip is 8 to 10 mm wide, and the screen is 43 mm. Anything that is tapped
needs room.

![The sizes of what is tapped](img/touch.svg)

| Size | Constant | For |
| --- | --- | --- |
| 88 px (7 mm) | `OS_TOUCH_FLOOR` | The smallest that anything tapped may be |
| 96 px | `OS_ROW_MIN` | Rows and buttons |
| 112 px | `OS_TOUCH_COMFY` | What is used while walking |
| 16 px | `OS_TOUCH_GAP` | Between two things that are tapped |

The shared components already have these sizes.

## Drawn small, tapped big

What must look small, such as a control over a map, keeps its size and answers in a
bigger area:

```c
lv_obj_set_size(pin, 44, 44);
os_touch_reach(pin, 44, 44);   /* answers to 88 × 88 */
```

The area grows on all four sides, so leave room between two of them or they take
each other's taps.

## Gestures

- A swipe down from the top opens the notifications. A surface that is dragged, such as a map or a game board, keeps the gesture to itself with `lv_obj_set_gesture_bubble(board, false)`.
- There is no gesture to go back: the *Back* button does that.
- A row is swiped aside to delete it. Do not give that movement another meaning.
- Holding a value copies it.

## Vibration

A tap that does something vibrates by itself. Call `os_haptic_click()` only for what
is not a tap: a card that was read, a level that reached zero.

## Checking it

On a computer's screen everything looks big enough. Let the simulator measure it:

```bash
./sim/build/aether_sim --audit-touch
```
