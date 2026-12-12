# Layout themes

A layout theme draws the whole menu from its JSON file. The engine supplies the data (systems, games, the selection,
the clock, the battery...), the buttons and the drawing. Where things go, how they look and how they move is up to
the theme. A theme is a layout theme when it has a `"screens"` member. Otherwise it is a colour theme over the Pixel
look (see `/usr/share/banana/themes/README.txt`).

> **New to themes?** [MAKE-A-THEME.md](MAKE-A-THEME.md) is a gentler introduction: changing colours, using the
> theme editor, your own pictures and fonts, and putting it on the card. This page is the exact reference.

`canvas.json` in `/usr/share/banana/themes` (copied to `banana/themes` on a new card) is a complete example. Copy it
and change it.

## Trying a theme on a computer

`make ui` builds banana-ui for the computer. This renders a theme headless to PNGs:

```sh
ui/tests/fixture.sh /tmp/fx      # a test library of made-up games
ui/banana-ui --headless /tmp/shot- --size 640x480 --assets ui/assets/rnds --banana ui/assets/banana \
    --systems system/rootfs/etc/banana/systems.conf --roms /tmp/fx/roms --data /tmp/fx/data \
    --theme my-theme.json --script "home 0; wait 1000; shot home; press a; wait 1000; shot lib"
```

Each `shot` writes `<prefix><name>-top.png` and `-bot.png`. Theme errors are printed as `banana-ui: theme: ...`. With
`"debug": true` in the theme they are also shown in red on the top screen.

## The file

```jsonc
{
  "name": "My theme",
  "base": "dark", "accent": "#7c9cff", "colors": { ... }, "fonts": { ... },   // as a colour theme: the Settings screen
  "font": "inter",              // the default font of text elements
  "vars": { "bg": "#10131c", "hi": "=accent" },          // names for values, usable in any expression
  "components": { "chip": { ...an element... } },        // reusable elements ("use": "chip")
  "input": { "library": { "down": "next", "up": "prev" } },  // what the buttons do (below)
  "hints": { "home": [["A", "Open"], ["Y", "Favorite"]] }, // the "hints" list's buttons per view
  "behavior": { "launchMs": 900, "scrollMs": 70, "settleMs": 600, "fps": 30, "wrap": false,
                "extraHints": true, "cues": { "insert": 560 },
                "scrollEase": "bounce",                           // optional: scrollMs is then the move's length, past and back
                "zoom": { "steps": 3, "start": 1 } },             // optional: the "zoom" hook, changed by zoomIn / zoomOut
  "screens": {
    "home":    { "top": [ ...elements... ], "bottom": [ ... ] },
    "library": { "top": [ ... ], "bottom": [ ... ] },
    "launch":  { "top": [ ... ], "bottom": [ ... ] },   // optional: the library's screens are used if it is missing
    "all":     { "top": [ ... ] }                       // drawn over every view (a status bar)
  }
}
```

`//` and `/* */` comments and trailing commas are allowed.

Each screen is 480 units high and 640 wide on both handhelds. The RG DS Plus's 1024 x 768 panels scale it by 1.6,
and text and shapes are drawn sharp at that size.

## Values: literals, expressions, templates

Any property can be:

- a literal: `"x": 20`, `"fill": "#202430"`, `"text": "Systems"`;
- an expression, starting with `=`: `"x": "=320 + pos * 160"`, `"fill": "=sel ? accent : '#202430'"`;
- a template, with expressions in braces: `"text": "{game.plays} plays · {game.time}"` (`{{` for a brace).

Expressions have numbers, strings (`'...'` or `"..."`), colours (`#abc`), `+ - * / %` (`+` joins strings),
`== != < <= > >=`, `&& || !`, `a ? b : c`, and these functions:

| | |
|---|---|
| maths | `min max clamp(v,lo,hi) abs floor ceil round(v,digits) sqrt pow sign mod(a,b) sin cos sind cosd lerp(a,b,t) step(edge,x) smoothstep(a,b,x)` |
| motion | `progress(ms_ago, duration)` 0..1, `easeIn easeOut easeInOut easeOutBack easeOutElastic bounce` (of 0..1), `pulse(time, period)` 0..1..0 |
| colour | `mix(c1, c2, t)`, `alpha(c, a)`, `lighten(c, t)`, `darken(c, t)`, `rgb(r,g,b)`, `rgba(r,g,b,a)`, `hsl(h,s,l[,a])` |
| text | `upper lower len substr(s,from,n) contains(s,part) replace(s,a,b) pad(n,width[,char]) fixed(n,digits) plural(n,'game') str num` |
| choice | `if(c, a, b)`, `pick(i, a, b, c...)`, `either(a, b, ...)` (the first one that isn't empty) |

Colours are `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, `rgb(...)`, `rgba(...)`, `transparent` or a few names.

## Hooks: what the expressions can read

| name | |
|---|---|
| `view` | `"home"`, `"library"` or `"launch"` |
| `W`, `H`, `screen` | the screen's size in units (640 x 480), 0 for the top screen and 1 for the bottom one |
| `time` | ms since the menu started. Using it redraws continuously at `behavior.fps`, so use it only for things that really move all the time |
| `glint` | a shine's sweep for an image's `glint`: 0..1 for 560 ms every 5 s from the last move, else -1. The menu wakes only for the sweeps |
| `clock`, `date` | `"13:01"` / `"01:01 PM"` (Settings' clock), `"10/02"` |
| `battery`, `charging`, `batteryMode` | percent (-1 unknown), 1 on the charger, `"icon"` / `"text"` (Settings) |
| `online`, `motion`, `brand` | Wi-Fi up, Settings' motion, `"Alpha 0.4.1"` |
| `accent`, `accent.light/.dark/.band/.low` | the accent colours (Settings' accent, or the theme's; a theme's `"accents": { "green": "#30d158", ... }` gives its own shade of each name Settings offers) |
| `palette.<name>` | a colour of the palette (`palette.ink`, ...) |
| `cursor`, `count`, `scroll` | the selection's index and the count in the current list (systems at home, games in a library); `scroll` is the selection's eased position, a fraction while it moves |
| `moved`, `entered`, `dir` | ms since the selection last moved, ms since the view changed, the last move's direction (1 / -1) |
| `launch.progress`, `launch.t` | 0..1 and ms through the launch view |
| `empty`, `empty.title`, `empty.hint` | a library with no games, and what to say about it |
| `zoom`, `zoom.steps`, `zoomed` | with `behavior.zoom`: the view's zoom, 0 to steps - 1 (its start until changed), kept for home and each system apart; ms since it last changed |
| `page`, `pages` | a `pages` list's page with the selection, and how many there are (by the theme's `columns` and `rows` vars) |
| `letter` | the selected game's first letter (`#` for a digit or anything else): the A-Z button's |
| `systems.count`, `games.count` | |
| `sys.*` | the selected system: `id name maker color icon games played time fav app apps hasResume resumeTitle resumeEyebrow resumeArt resumeBox resumeCart resumeLabel index` |
| `game.*` | the selected game (library and launch): `title sub plays last time art box cart label marquee icon rom romIcon achA achB achLabel achProgress fav index systemId systemName`; its details, "" when unknown (Scrape artworks fills them): `genre year developer publisher players esrb` |
| `item.*`, `i`, `n`, `sel`, `rel`, `pos`, `first`, `last`, `ix`, `iy` | inside a list item: its own system's or game's fields (as above; `key label` for hints), its index, the count, whether it is selected, its distance from the selection (`rel` whole, `pos` eased), and where the list put it |
| your `vars`, a component's `with` | |

Pictures from hooks (`sys.icon`, `game.art`...) are full paths. A theme's own files are relative to its JSON file.
`game.romIcon` is a DS game's own icon from its ROM. `marquee` is the game's logo (`media/marquee/<rom name>.png`, which a box-art fetch
downloads from libretro, or gamelist.xml's `<marquee>`), and a DS game's own icon; "" without one.

## Elements

An element is an object with a `type`: `rect`, `text`, `image`, `group` or `list`. Without a `type`, it is a group if
it has `children`, text if it has `text`, an image if it has `src`, a list if it has `source`, and a rect otherwise.
An array of elements is a group of them.

### Common properties

| | |
|---|---|
| `x`, `y`, `w`, `h` | position and size in the parent, in units or `"50%"` of the parent. A rect or group without `w`/`h` fills its parent, and text is as big as its lines |
| `right`, `bottom` | distance from the parent's right or bottom edge (with `x` and no `w`: stretches) |
| `anchor`, `ax`, `ay` | which point of the element `x`/`y` place: `"center"`, `"top right"`, `"bottom"`..., or 0..1 |
| `scale` | grows or shrinks the element and its children about its anchor |
| `opacity` | 0..1, multiplied into its children |
| `visible` / `if` | false: not drawn (nor its children) |
| `clip` | children cut to the element's box |
| `states` | `[{ "when": "=sel", "fill": "#fff", "scale": 1.1 }, ...]`: properties that replace the others while `when` holds (the last one wins) |
| `smooth` | `{ "x": 120, "scale": 90 }` (time constants in ms), or one number for x, y, w, h, opacity and scale. The property eases towards its value instead of jumping |
| `ease` | `"bounce"`: `smooth`'s numbers are durations instead, each move going a little past its value and back (Banana's own themes' curve) |
| `onTap` | a button the element acts as when tapped: `"a"`, `"b"`, `"left"`... |
| `use`, `with` | a component, with the element's own properties over the component's; `with: { "label": "Play" }` sets names for its expressions |

### rect

`fill` (or `color`); `gradient: { "angle": 180, "stops": ["#000", "#123 40%", "#fff"] }` (CSS angles: 180 runs top to
bottom); `radius` (a number, `"50%"` for a pill or a circle, or `[tl, tr, br, bl]`); `border` and `borderColor` (or
`border: { "width", "color" }`); `shadow: { "x", "y", "blur", "spread", "color" }`.

### text

`text`, `font`, `size`, `color`, `align` (`left`, `center`, `right`, within `w`), `valign` (`top`, `middle`, `bottom`,
within `h`), `upper`, `spacing` (letter spacing), `wrap`, `maxLines`, `lineHeight`, `ellipsis` (default on: a line
longer than `w` ends in ...), `shadow: { "x", "y", "color" }`, `outline: { "width", "color" }`.

Fonts are named in the theme's `fonts` (`"title": "mine/Title.ttf"`) or are built in: `pixel`, `pixel-medium`
(Pixelify Sans), `inter`, `inter-medium`, `inter-semibold`, `inter-bold`.

### image

`src`, `fallback` (another source when `src` is empty or doesn't load), `fit` (`cover`, `contain`, `fill`, `coverTop`,
`pixel` stretched without smoothing, `pixelContain` whole multiples of its pixels), `radius`, `tint` (multiplied),
`crop` (`cardLabel`: a real DS card scan's artwork, `noStrip`: a DS box without its white strip), `placeholder` (a
colour shown while it loads or when there is nothing), `glint` (`"=glint"`: a slanted band crossing the picture as
drawn) in `glintColor` (`#ffffff48`). Pictures are decoded and fitted off the main thread.

### group

Children, drawn in order. It can paint a box behind them like a rect (`fill`, `gradient`, `radius`, `border`,
`shadow`). `layout: "row"` or `"column"` places the children one after another: `gap`, `padding`, `justify`
(`start`, `center`, `end`, `between`), `align` (across: `start`, `center`, `end`). A row or column without `w`/`h` is
as big as its children (a pill as wide as its text).

### list

One `item` element repeated for each entry of a `source`: `systems`, `games` (the current library), `hints` (the
buttons of `hints` plus Banana's own, such as SELECT Search), or `range` (`count` items with only `i`).

| | |
|---|---|
| `direction` | `row`, `column`, `grid` (`columns`), `pages` (`columns` x `rows` a page, the pages side by side `pageW` apart, the list's width by default; the selection's page slides into view), or `free`: the item places itself from `pos`/`rel` (a carousel, a wheel, a fan: `"x": "=320 + pos * 140", "scale": "=1 - abs(pos) * 0.1"`) |
| `itemW`, `itemH`, `gap`, `stepX`, `stepY` | the items' size and spacing |
| `scrollMode` | `center` (the selection stays in the middle), `edge` (scrolls when it would leave the box), `none` |
| `loop` | the list wraps around (with `behavior.wrap` for the buttons) |
| `flow` | each item as wide (row) or high (column) as its own content: hint chips |
| `range` | a free list draws the items this far from the selection (8) |
| `selectedOnTop` | the selected item drawn last, over its neighbours (default true) |

Only the items in view are drawn, so a list of a thousand games costs what the visible ones cost. Tapping an item
selects it, and tapping the selected one again opens it.

## Buttons

`input.<view>.<button>` (`home` and `library`; buttons `left right up down a b x y l r l2 r2`: L2 and R2 are L and R
unless the theme maps them, and then only the theme's) is one of: `prev`, `next`
(`prev:5` moves 5: a grid's rows), `first`, `last`, `open` (home: the system, or starts an app; library: the game),
`back`, `fav`, `resume` (home: the system's last game), `prevSystem`, `nextSystem`, `prevRow`, `nextRow` (as many as the
theme's `columns` var), `gridLeft`, `gridRight`, `gridUp`, `gridDown`, `prevPage`, `nextPage` (a `pages` list: left and right
go on to the page beside at a row's end, up and down stay on the page), `zoomIn`, `zoomOut` (`behavior.zoom`),
`nextLetter`, `prevLetter` (the library: the first game of the next or the previous letter), `none`. `swipeLeft` and
`swipeRight` are the bottom screen's swipes across, away from a list the finger drags (nothing without them). An element's `onTap` is a button
(`"a"`, `"l"`...; `"x"`, `"start"` and `"select"` do what the buttons do: a game's page, Settings, Search) or
`"do:<action>"`. START (Settings) and
SELECT (search) stay Banana's, and so does the back button: B, in every theme and on every page. The defaults are the Carts theme's: home left/right/up/down/L/R move, A opens, X
resumes, Y stars; library left/right move, up/down move 10, L/R change system, A plays, B goes back, Y stars.

A starts the `launch` view, which lasts `behavior.launchMs`. Its `cues` play the theme's sounds at those ms (`insert`).
Then the game starts.

## Speed

The menu redraws only while something moves: the eased scroll, `smooth` values, `behavior.settleMs` after a move or
a view change (for the theme's `progress(moved, ...)` animations), the launch, or a theme that reads `time`. Shapes,
text and fitted pictures are made once and kept, and the screens' unchanged parts aren't copied again.

## What it can't do (yet)

- Rotation and skew: elements stay upright rectangles.
- Blur of what's behind an element, and blend modes other than normal.
- Masks other than rounded corners.
- Momentum after a flick. (A list of systems or games can be dragged: a `row` across, a `column` or `grid` up and
  down, a `free` list either way, a step per `itemW` / `itemH`. Not with `scrollMode` `none`, nor `edge` with `loop`.)
- Lists of other things than systems, games and hints (achievements, the settings).
- Settings and the keyboard keep their own look (the theme's `colors`, `accent` and `fonts` still apply to them).
- 3D: the Carts theme's rendered cartridges aren't available as an element.
