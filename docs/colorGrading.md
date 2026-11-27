# Color grading in ourCraft

Press **F6** (fn+F6 on a Mac) in game to open the **Color grading** panel. The mouse is free while it is open; F6 or Escape closes it and saves. Right-click any control to reset it, and Ctrl+click it to type a value. Untick **On** at any time to compare with the ungraded picture.

This guide explains what each control does, the order they run in, how colorists approach a grade, and good values to start from. Every picture is from the game at 1920x1080 (shown at 640x360): the test2 meadow at about 3 pm in clear weather, with the saved settings (PBR neutral tone mapper and its base adjustments). In each pair, the left picture is ungraded.

## The two jobs: make it right, then make it feel

Colorists split grading into two steps, and do them in this order:

1. **Correction (balance).** Make the picture *right*: bright enough, whites that look white, greys that look grey, and contrast that fits the screen. A corrected picture has no mood yet. It looks like the world.
2. **The look (the grade).** Make the picture *feel* like something: a warm afternoon, a cold morning, an old photograph, a film. This is where you choose colors on purpose.

Mixing the two up is the most common beginner mistake. A warm look on top of a picture that is already too yellow just looks wrong. Balance first, then add the look.

## The order the picture goes through

```
 the rendered light (HDR: linear, no upper limit; the sun is far brighter than 1)
   |
   |  1. Balance           exposure, white balance, contrast, brightness, color filter, saturation
   |     Base adjustments  vibrance, gamma, shadow/highlight boost, lift, gain (older; in Settings too)
   v
 2. Tone mapper            squeezes unlimited light into the screen's 0..1, then the sRGB curve
   |
   v  (now screen values: 0 is black, 1 is white, 0.5 is the middle of the screen's range)
 3. Look                   contrast curve (toe, shoulder), lift/gamma/gain, a hue for each range,
   |                       saturation, color boost, pop color, hue curves, print film, density
   |                       (halation is added first, found from step 1's light)
   |                       (its warmth and tint go into step 1's white balance)
   v
 4. Lens and finish        film grain (by tone), vignette, then FXAA and sharpening; aberration is read first
```

Why the order matters:

- **Before the tone mapper**, the picture is *light*. Doubling it (exposure 2) is exactly one photographic stop brighter, and a white balance acts like changing the color of the sun. These controls behave like a camera's.
- **The tone mapper** decides how bright things roll off into white, and how colors fade as they get very bright. Changing it changes the whole character of the picture.
- **After the tone mapper**, the picture is what the screen shows, 0 to 1. This is where a colorist's controls make sense: "lift the blacks", "pull down the whites", "push the shadows toward teal". Black stays black and white stays white unless a control is about them.

## Red, green and blue separately

Ten controls have a value for each color channel: **Exposure**, **Contrast**, **Midpoint** and **Brightness** in the Balance, and the Look's **Contrast**, **Toe**, **Shoulder**, **Shadows (lift)**, **Midtones (gamma)** and **Highlights (gain)**. The small box before each one links the channels, and it starts ticked, so each is one slider that moves red, green and blue together, as before. Untick it and the control splits into three tinted sliders (R, G, B). Ticking it again sets all three to their average. A control whose channels differ always shows split. The presets set every channel alike, and changing one channel shows "(changed)" by the preset name.

![The panel with Contrast and Shadows (lift) split](colorGrading/panel-channels.jpg)

Using a control on one channel colors the picture *by brightness*, which a filter or white balance can't do. A contrast that is stronger in blue gives cool, blue highlights and a bluer sky over warmer, deeper shadows. Lifting only blue's black gives a cool, matte shadow:

| All channels linked | Look contrast R 0.1, G 0.15, B 0.5 | Shadows (lift) B 0.07, G 0.02; Highlights (gain) R 0.04 |
|---|---|---|
| ![](colorGrading/channels-linked.jpg) | ![](colorGrading/channels-contrast-blue.jpg) | ![](colorGrading/channels-lift-blue.jpg) |

Keep channel differences small (a few hundredths for lift, a tenth or two for contrast): the eye sees a channel tint long before it sees a brightness change.

Not split: **Temperature**, **Tint**, **Warmth**, **Green-magenta** and the **Color filter** are color controls already. **Saturation**, **Vignette**, **Aberration** and **Grain** have no meaning per channel. **Sharpen** is left whole on purpose: sharpening one channel more than the others puts colored fringes on every edge. The **base adjustments** (Gamma, boosts) stay single: they are older controls that are also in the Settings menu, and the Look's Midtones (gamma) now does a per-channel gamma.

## 1. Balance (before the tone mapper)

| Ungraded | Exposure 1.8 | Exposure 0.55 |
|---|---|---|
| ![](colorGrading/neutral.jpg) | ![](colorGrading/exposure-up.jpg) | ![](colorGrading/exposure-down.jpg) |

**Exposure** multiplies the light: 2 is one stop brighter, 0.5 one stop darker. Set this first, so that the important things (the ground, the trees) sit in the middle of the range and the sky is bright but not blank. Good range: 0.7 to 1.5.

| Temperature +0.5 | Temperature -0.5 |
|---|---|
| ![](colorGrading/temperature-warm.jpg) | ![](colorGrading/temperature-cool.jpg) |

| Tint +0.5 | Tint -0.5 |
|---|---|
| ![](colorGrading/tint-magenta.jpg) | ![](colorGrading/tint-green.jpg) |

**Temperature and Tint** are the white balance: they change the color of the light itself, the way a camera's white balance does. Temperature goes from blue (left) to orange (right), and tint from green (left) to magenta (right). Use them to make white things (snow, birch bark, clouds) look white. Small moves matter. ±0.1 to ±0.2 is a lot; the ±0.5 shown here is extreme. On a blue sky, strong warming turns it grey-green, and strong cooling pushes it toward violet once the tone mapper squeezes its blue.

**Contrast** and **Midpoint** stretch the light around a pivot (0.18 is mid grey in light). Above 1, everything brighter than the midpoint gets brighter and everything darker gets darker. Usually leave this at 1 and do contrast in the Look instead, where it is easier to control.

**Brightness** adds a little light everywhere. Because the shadows are small numbers in light, a tiny value (0.01) lifts them a lot. **Color filter** multiplies the light by a color, like a gel over the lens. **Saturation** here is the main saturation (also in Settings).

## 2. Tone mapper

| ACES | AgX | ZCAM |
|---|---|---|
| ![](colorGrading/tonemapper-aces.jpg) | ![](colorGrading/tonemapper-agx.jpg) | ![](colorGrading/tonemapper-zcam.jpg) |

| Uncharted | PBR neutral (yours) |
|---|---|
| ![](colorGrading/tonemapper-uncharted.jpg) | ![](colorGrading/neutral.jpg) |

- **ACES**: contrasty and saturated, the "video game" look. Very bright colors shift (blue skies toward cyan, fire toward yellow).
- **AgX**: soft and natural; very bright colors fade gracefully to white, like film. Often the best base for a filmic grade.
- **ZCAM**: perceptual. It keeps colors' hue as they brighten.
- **Uncharted**: a gentle filmic curve, lower contrast.
- **PBR neutral**: keeps colors almost exactly as they were made, compressing only the very brightest. Faithful to the textures; a good neutral starting point for a grade.

**Base adjustments** (a folded section under the tone mapper) are the older controls from the Settings menu: vibrance, gamma, shadow boost, highlight boost, lift and gain. They act on the light before the tone mapper and are kept so your saved look stays the same. They do not all do what their names suggest. **Shadow boost** brightens everything *except* the darkest parts (it is full from linear 0.5 up), and **Gamma** above 1 darkens the darks and brightens light above 1. The panel's tooltips say exactly what each does. For new grades, use the Look section instead.

## 3. The look (after the tone mapper)

This is the section the presets set. Everything here works on what the screen shows.

### Contrast, toe and shoulder (the curve)

| Contrast +0.7 | Contrast -0.7 |
|---|---|
| ![](colorGrading/contrast-up.jpg) | ![](colorGrading/contrast-down.jpg) |

| Toe +1 (deep shadows) | Toe -1 (open shadows) |
|---|---|
| ![](colorGrading/toe-up.jpg) | ![](colorGrading/toe-down.jpg) |

| Shoulder +1 (bright highlights) | Shoulder -1 (soft highlights) |
|---|---|
| ![](colorGrading/shoulder-up.jpg) | ![](colorGrading/shoulder-down.jpg) |

Imagine a graph from input brightness (left to right) to output brightness (bottom to top). Ungraded, it is a straight diagonal line. **Contrast** bends it into an S. The dark half goes darker and the bright half brighter, while black, the middle and white stay where they are. The **toe** is the dark half of that curve alone and the **shoulder** the bright half. Contrast simply adds to both.

- Toe right: deep, rich shadows (crushing detail at the extreme). Toe left: lifted, airy shadows.
- Shoulder right: bright, sunny highlights. Shoulder left: soft, rolled-off highlights, like film.

Good range: contrast -0.3 to +0.4.

### Shadows, midtones, highlights (lift, gamma, gain)

| Shadows (lift) +0.12 | Shadows (lift) -0.08 |
|---|---|
| ![](colorGrading/shadows-up.jpg) | ![](colorGrading/shadows-down.jpg) |

| Midtones (gamma) +0.45 | Midtones (gamma) -0.45 |
|---|---|
| ![](colorGrading/midtones-up.jpg) | ![](colorGrading/midtones-down.jpg) |

| Highlights (gain) +0.3 | Highlights (gain) -0.3 |
|---|---|
| ![](colorGrading/highlights-up.jpg) | ![](colorGrading/highlights-down.jpg) |

These are the three classic level controls on every grading desk:

- **Shadows (lift)** moves black. Right lifts black toward grey (the "faded" or "matte" look); left crushes the darkest parts to pure black. White stays.
- **Midtones (gamma)** bends the middle: right brighter, left darker. Black and white stay. This is the best "make it brighter or darker" control in the Look, because it never clips.
- **Highlights (gain)** scales everything from white down: right brighter (the brightest parts clip to white), left dims white to grey. Black stays.

Good ranges: shadows -0.03 to +0.08, midtones -0.3 to +0.2, highlights -0.15 to +0.1.

### A color for each range (split toning)

| Shadow color (blue) 0.6 | Midtone color (gold) 0.6 | Highlight color (orange) 0.6 |
|---|---|---|
| ![](colorGrading/shadow-hue.jpg) | ![](colorGrading/midtone-hue.jpg) | ![](colorGrading/highlight-hue.jpg) |

Each row has a swatch (click it for a color wheel) and an amount. The range is pushed toward the swatch's hue by that amount, without making it brighter or darker. The shadows are the dark parts, the highlights the bright parts, and the midtones what is between. The three overlap smoothly, so there are no hard edges.

This is the heart of most "looks":

- **Complementary split** (teal shadows, orange highlights): the blockbuster look. The two colors sit opposite each other on the color wheel, so the picture feels colorful even at modest saturation.
- **Warm highlights, cool shadows**: how sunlight works outdoors, since the sun is warm and the sky lighting the shadows is blue. It feels natural and pleasant.
- **Cool highlights, warm shadows**: unnatural and uneasy, useful for horror or night.

Amounts of 0.05 to 0.3 are normal. The 0.6 shown above is very strong. Shadow colors change the grass a lot (green pushed toward blue becomes teal), because most of the grass is in the shadows' range.

### Warmth, green-magenta, saturation

| Look saturation 0.4 | Look saturation 1.6 |
|---|---|
| ![](colorGrading/saturation-down.jpg) | ![](colorGrading/saturation-up.jpg) |

**Warmth** and **Green-magenta** are the look's own white balance: they are added to the balance section's temperature and tint, so the look can be warm while your balance stays correct. **Look saturation** goes from 0 (black and white) to 2. Muted looks sit around 0.6 to 0.9 and vivid ones at 1.1 to 1.35.

### Color boost and pop colors

| Pop color 1 off / on (red-orange 0.6, Dense film preset) |
|---|
| ![](colorGrading/dense-film-pop.jpg) |

- **Color boost** (-1 to 1) changes the saturation of the *dull* colors only. Each pixel is judged by how colorful it already is: left mutes the dull colors toward grey while the vivid ones keep most of theirs, right makes the dull ones richer. At -1 a pure color keeps all of its saturation, a half-saturated one half. It is DaVinci Resolve's **Color Boost**.
- **Pop color 1, 2 and 3** each make one hue more saturated and leave the rest alone. Pick the hue with the swatch (only its hue matters) and set how much: 1 makes that hue three times as saturated. Each has its own **width**: how wide a band of hues around it takes the pop, full at its hue and fading to none half the width either side (50 degrees by default; the color wheel is 360). Where two bands overlap, both add. Each is one point raised on Resolve's **Hue vs Sat** curve. They start as red-orange, blue and purple, all at 0. The presets use the first one only and set the other two to 0, except **Muted, vivid accents**, which uses all three.

Together they give the look where everything is a little muted and a few colors stand out: turn Color boost or Look saturation down, then pop the colors you care about (red flowers, a sunset's orange, the sea's blue).

| Dense film as it comes (left, pop 1 red-orange) and with pop 2 blue and pop 3 purple at 0.6 (right) |
|---|
| ![](colorGrading/pop-colors.jpg) |

On the right the sky and the water turn deep blue and the purple flowers more vivid, while the grass stays as muted as before.

![The three pop colors in the panel](colorGrading/panel-pop-colors.jpg)

#### See through haze

| The far red trees with See through haze off (top) and on (bottom): pop 1 red at 1, width 60, pop 2 blue at 1 |
|---|
| ![](colorGrading/see-through-haze.jpg) |

Far away, the world fades into the sky's color (the distance haze). That moves a far color's hue toward the sky's and dulls it: a red tree 30 blocks off is about 28 degrees nearer magenta and half as saturated as one close by, so it falls outside a red pop color's band and stays dull.

**See through haze** (on by default, just above Reset look) fixes that. For each pixel the game works out how much haze is in front of it (from its distance and height, the same sums the world's fog uses), takes the haze back out to find the color underneath, and judges the hue there. The pop is then applied to that color *under* the haze, and the haze stays in front: a far red tree is as red as a near one, seen through the same mist. The haze itself is treated as the sky beside it, so a blue pop deepens the sky and the fog toward it together and the horizon shows no line. Up close, where there is no haze, nothing changes. The hue curves work the same way.

Turn it off and the pop colors and hue curves judge the color as it is on the screen, haze included, which is how they worked before. It only undoes the distance haze, not the weather's fog (snow, heavy rain), and it is off under water.

#### Trees at noon (Sunlit leaves)

| Noon (day time 0.25), Dense film with a red pop: Sunlit leaves 0, as before (left), and 0.6 (right) |
|---|
| ![](colorGrading/sunlit-leaves.jpg) |

A pop color can only boost the color that is there. At noon the sun stands overhead, and a block's sides take no direct sun, so the sides of the trees you look at were in shade: dark red, and the bright noon haze pushed them toward magenta, outside a red pop's band. In the afternoon the low sun lit those sides and the reds popped, so the trees looked duller at noon than later in the day.

**Sunlit leaves** (the game's graphics settings, next to Horizon fog; 0.6 by default) lights leaf blocks as the clumps of leaves they are rather than flat walls: some leaf on every side faces the sun. At 0.6, with the sun straight overhead, a leaf block's side takes half the sun its top does, and its shadows and sky light follow. A side facing the sun is as before, one facing away stays in shade. At 0 leaves are lit as stone is. It changes every tree, not only the red ones, and nothing else.

### Density

| Density 0 / 0.4 / 0.8 on the Dense film preset: the meadow (top) and the dry plain |
|---|
| ![](colorGrading/density.jpg) |

**Density** (0 to 1) darkens each color by how saturated it is, the way film stock does: film makes color with dyes, and the more dye a color needs, the darker it prints. Greys, white and black stay as they are. A pure color loses up to half its brightness at 1, and a half-saturated one a quarter. Hue and saturation don't change, only brightness.

It is what colorists mean by "rich, dense color": the colors look deep and heavy instead of bright and candy-like, without turning the saturation up. Above, the grass, wheat and red leaves get deeper while the white flowers, birch bark and grey stone stay where they were. 0.2 to 0.5 is the usual range. Because almost everything in the game has some color, density darkens the whole picture a little too: at 0.4 the meadow's average brightness drops by about a tenth, so you may want Midtones up a touch.

### Hue curves

| Neutral / Hue vs hue: green -30, yellow and cyan -15 (top); Hue vs saturation: green 0.35, yellow 0.5, cyan 0.6 / Hue vs brightness: blue -0.7, cyan -0.4, purple -0.3 (bottom) |
|---|
| ![](colorGrading/hue-curves.jpg) |

Open **Hue curves** in the Look section for three curves, DaVinci Resolve's Hue vs Hue, Hue vs Sat and Hue vs Lum. Each one goes across the color wheel (red at both ends, the strip under it shows which hue is where) and has a point at eight hues: red, orange, yellow, green, cyan, blue, purple and magenta. Click near a point and drag it up or down. Right-click resets the nearest point, and **Flat** puts a whole curve back. The curve between the points is smooth, so colors between two points take some of each.

![The three curves in the panel](colorGrading/panel-hue-curves.jpg)

- **Hue vs hue** turns those colors toward a neighboring hue, up to 60 degrees: up moves them to the right along the strip (red toward orange, green toward cyan), down to the left (green toward yellow). Above, the grass turns olive and autumnal.
- **Hue vs saturation** multiplies those colors' saturation: 0 grey, 1 as is, 2 twice. Above, the grass goes grey-green while the purple flowers and the sky keep their color. It is like the pop colors with a point at every hue.
- **Hue vs brightness** darkens or brightens those colors: -1 half as bright, 1 twice, at full color. The duller a color, the less it changes, and greys never do. Above, a darker blue sky, like a polarizing filter.

Each reads the pixel's hue before any of them changes it. Greys, black and white have no hue and are never changed. Like the pop colors, they read far colors through the haze (see **See through haze** above). The presets leave Hue vs hue and Hue vs luminance flat, and choosing one flattens them. Hue vs saturation is flat in all but **Muted, vivid accents**, which sets its own points.

**Muted world, a few vivid colors.** Turn the Look's **Saturation** down to mute everything evenly (0.45 is about half), then raise the Hue vs saturation points of the colors you want back. Each point multiplies, so a point at 2 on top of 0.45 brings that color back to about full. Keep the points under the world's dull colors (orange and yellow for dirt, dry grass and sand) at or below 1. On the test2 plains the leaves sit at about 346 degrees (between magenta and red), the grass at 94 (between yellow and green), dirt and dry grass at 43 (between orange and yellow), the water at 187 (cyan) and the sky at 210 (between cyan and blue). Grass and dirt are only 50 degrees apart, so the yellow point between them stays at 1: higher greens the dirt, lower dulls the grass. That is the **Muted, vivid accents** preset, with three pop colors on top: pink-red on the leaves (346 degrees), yellow-green on the grass (80) and a little blue. The curve alone leaves the leaves and grass short of vivid; the pops take them the rest of the way.

Uses: keep grass from going neon (green's saturation down a little), make a sky deeper (blue's brightness down), warm the greens toward yellow for late summer, or mute everything but one color with Hue vs saturation.

### Print film and halation

Two things a real film camera and projector do to the picture.

| Neutral (left) and Print film 1 (right): the meadow and the dry plain |
|---|
| ![](colorGrading/print-film.jpg) |

**Print film** (0 to 1) is the curve of print stock, the film a movie used to be printed on for the cinema. Print stock has three dye layers, and each answers light with its own S-shaped curve: red's is the steepest, blue's the flattest. So every channel gets its own S-curve about the middle. Contrast goes up, mid grey stays grey, the shadows lean cyan-blue and the highlights lean warm, and black and white stay where they are. It runs last of the tone controls, as a colorist grades "under" the print. It adds contrast of its own, so with it on you may want less Toe or Contrast. 0.3 to 0.7 is a good range.

| Halation 0 / 0.5 / 1 on the Dense film preset, 2x on trees against the low sun |
|---|
| ![](colorGrading/halation-sun.jpg) |

**Halation** (0 to 1) is film's red-orange glow just outside bright edges. Strong light passes through the film, bounces off its back and exposes the red layer a second time around the bright spot. On film it shows as an orange rim on dark branches against a bright sky, around the sun, and around lamps. The game finds what is bright from the light *before* the tone mapper (so it knows the sun is far brighter than the sky) and adds the fringe to the picture before the rest of the look. The fringe goes only outside the bright parts, so the sky itself doesn't turn pink.

- **Halation size**: how far the fringe reaches past a bright edge, in pixels at 1080 lines (default 10).
- **Halation from**: how bright light must be to halate, where 1 is white before the tone mapper (default 0.3). Lower and the daytime sky behind leaves glows too; higher and only the sun, lamps and glints do. In the meadow at midday it barely shows, as on real film; it comes alive with a low sun, lamps at night, and water glints.

## Night grade

A grade made at noon is made for bright, white light. At night nearly everything in the picture is dark and dull, and the same controls act differently: Vibrance pushes dull colors hardest, so the night's blue gets louder, and a Gamma above 1 that adds punch at noon crushes the dark to black. The **Night** section changes the grade after sunset, fading in with the night sky (the readout next to the checkbox shows how much right now). Each control changes the day's value rather than replacing it, so whatever you change in the day grade carries into the night.

- **Night grade**: on or off (on by default).
- **Saturation**: multiplies Look saturation at night (default ×0.85; 1 changes nothing). The eye sees less color in the dark.
- **Vibrance kept**: how much of Vibrance's boost stays at night (default 0.4).
- **Gamma kept**: how much of Gamma's darkening of the darks stays at night (default 0.5). Lower opens up the shadows.
- **Moonlight warmth**: the color of the night's light, the moon and the sky light (default −0.08, a touch cooler). Torches and other lights keep their own warm color, so a cool night sets them off.
- **Night brightness**: how bright the night's light is: the moon, the sky light and the night sky (default ×1). Torches and other lights stay as bright as they are, so a dark night makes them matter.

These last two change the light, not the picture: lowering the picture's exposure at night would dim a torch as much as the moonlit ground.

With grading turned off (the On box at the top) the night grade is off too.

## The presets

Choose one from **Preset** in the Look section. A preset sets every control in that section. Your balance, tone mapper and lens settings are not touched. After choosing one you can change anything. The picker then shows the preset's name with **(changed)**, and **Revert** puts it back as it came. A preset is a starting point, not a finished grade.

The left column is the meadow and the right is the dry plain by the sea, so each look is shown on a green scene and a warm one. All presets next to Neutral on one sheet: [presets-vs-neutral.jpg](colorGrading/presets-vs-neutral.jpg).

| | Meadow | Dry plain |
|---|---|---|
| **Neutral**: no look | ![](colorGrading/preset0-meadow.jpg) | ![](colorGrading/preset0-plain.jpg) |
| **Warm afternoon**: warmer white balance, gold in the highlights and mid tones, a brighter middle, a little more color | ![](colorGrading/preset1-meadow.jpg) | ![](colorGrading/preset1-plain.jpg) |
| **Cool morning**: cooler balance, blue shadows, softer contrast, lifted blacks, less color | ![](colorGrading/preset2-meadow.jpg) | ![](colorGrading/preset2-plain.jpg) |
| **Filmic teal-orange**: teal shadows, orange highlights, more contrast | ![](colorGrading/preset3-meadow.jpg) | ![](colorGrading/preset3-plain.jpg) |
| **Faded matte**: blacks lifted to grey, whites dimmed, soft curve, muted color | ![](colorGrading/preset4-meadow.jpg) | ![](colorGrading/preset4-plain.jpg) |
| **Moody**: little color, blue-green shadows, darker mid tones, deep toe, held-back highlights | ![](colorGrading/preset5-meadow.jpg) | ![](colorGrading/preset5-plain.jpg) |
| **Vivid**: more color and contrast, slightly brighter middle | ![](colorGrading/preset6-meadow.jpg) | ![](colorGrading/preset6-plain.jpg) |
| **Black and white**: no color, a stronger S-curve | ![](colorGrading/preset7-meadow.jpg) | ![](colorGrading/preset7-plain.jpg) |
| **Dense film**: highlights held down, deeper shadows, dull colors muted, density 0.4, warm reds and oranges popping, print film's curve and a red halation ([the recipe](#recipe-rich-dense-film)) | ![](colorGrading/preset8-meadow.jpg) | ![](colorGrading/preset8-plain.jpg) |
| **Muted, vivid accents**: the world muted to about half, then **Hue vs saturation** turns the red trees, grass, water and sky back up while dirt, dry grass, sand and stone stay a soft grey-brown; a little contrast and density | (no picture yet) | (no picture yet) |

What is in each (warmth / contrast, toe, shoulder / shadows, midtones, highlights / colors with their amounts / saturation):

| Preset | Warmth | Curve (contrast, toe, shoulder) | Levels (shadows, mids, highs) | Colors | Saturation |
|---|---|---|---|---|---|
| Warm afternoon | +0.2 (tint +0.02) | 0.1, 0, 0.15 | 0.01, 0.08, 0 | shadows brown 0.06, mids gold 0.1, highs orange 0.12 | 1.12 |
| Cool morning | -0.15 (tint +0.02) | -0.1, -0.2, 0 | 0.03, 0.05, -0.03 | shadows blue 0.12, mids pale cyan 0.04, highs cyan 0.06 | 0.9 |
| Filmic teal-orange | +0.08 | 0.3, 0.1, 0 | 0, 0, 0 | shadows teal 0.3, mids orange 0.12, highs orange 0.3 | 1.1 |
| Faded matte | +0.05 | -0.15, -0.6, -0.3 | 0.08, 0.05, -0.08 | shadows grey-teal 0.12, highs cream 0.1 | 0.72 |
| Moody | -0.1 | 0.25, 0.4, -0.2 | -0.01, -0.2, -0.05 | shadows blue-green 0.25, mids 0.08, highs pale blue 0.08 | 0.55 |
| Vivid | +0.05 | 0.3, 0.1, 0.15 | 0, 0.08, 0.03 | none | 1.35 |
| Black and white | 0 | 0.35, 0.15, 0.1 | 0, 0, 0 | none | 0 |
| Dense film | +0.05 | 0, 0.4, -0.25 | -0.03, 0.08, -0.05 | none; color boost -0.5, pop red-orange 0.6 (width 60), density 0.4, print film 0.5, halation 0.5 (size 10, from 0.3) | 0.85 |
| Muted, vivid accents | 0 | 0.12, 0, 0 | 0, 0, 0 | none; density 0.25; Hue vs saturation red 2, orange 0.8, yellow 1, green 2, cyan 2, blue 1.6, purple 1, magenta 1.6; pops pink-red 0.7, blue 0.19, yellow-green 1 (width 50 each) | 0.45 |

## How to grade, step by step

1. **Pick the tone mapper** you like the bones of. PBR neutral or AgX are good bases for grading; ACES already has a strong look of its own.
2. **Balance.** Find something white or grey in the world (snow, birch, stone, clouds). Move **Temperature** and **Tint** until it looks neutral, then set **Exposure** so the ground sits mid-way and the sky is bright but still blue. Check at noon *and* at sunset: a balance should work in both.
3. **Shape the light (the Look's curve and levels).** Add a little **Contrast** (0.1 to 0.3). If the shadows are muddy, raise **Midtones** a touch rather than the exposure. Decide on the blacks: deep (toe right) or soft (shadows lift right).
4. **Add color.** Choose a **shadow color** and a **highlight color**, usually opposites on the wheel or warm-over-cool. Start each at 0.1 and raise it slowly. Then set **Look saturation**.
5. **Finish.** A little vignette (0.15 to 0.3), sharpening near at 0.4 to 0.8 with far at 0 to 0.3, and grain at 0.2 to 0.4 if you want a filmic texture.
6. **Compare often.** Untick **On** to see where you started. Look away for a minute and come back: eyes adapt to a tint within seconds, so a grade that feels right after five minutes of staring is usually too strong. When in doubt, halve it.

Rules of thumb:

- Move one control at a time, and use small steps.
- Protect skin and sky: if the sky turns grey or green, the warmth or a highlight color is too strong.
- A good grade survives every time of day, weather and biome. Try yours at night, in rain, underground and in snow before keeping it.

## 4. Lens and finish

| Aberration 0.3 | Aberration 1 |
|---|---|
| ![](colorGrading/aberration-03.jpg) | ![](colorGrading/aberration.jpg) |

| Film grain 0.3 | Sharpen 1 everywhere (left: off), 3x zoom on leaves |
|---|---|
| ![](colorGrading/grain-03.jpg) | ![](colorGrading/zoom-sharpen.jpg) |

![Film grain at 1, 3x zoom on the sky (left: off)](colorGrading/zoom-grain.jpg)

| Vignette 0.7 |
|---|
| ![](colorGrading/vignette.jpg) |

- **Vignette** darkens the corners and draws the eye to the middle. 0.15 to 0.3 is subtle, and 0.7 (above) is heavy.
- **Sharpen** is AMD's contrast-adaptive sharpening. It brings back texture detail that anti-aliasing softens, and sharpens less where there is already strong contrast, so edges don't get halos. It goes by distance from the camera (see below).
- **Aberration** is the color fringing of a cheap lens: red pushed outward and blue inward, growing with the square of the distance from the middle. It is zero at the centre and round on a wide screen, and each color is spread over a short streak so the fringe is soft. 1 is 12 pixels at the corners at 1080 lines. 0.2 to 0.4 is believable.
- **Film grain** is soft grey specks, a new pattern 24 times a second (film's rate), with none on pure black or white. 0.2 to 0.4 gives texture without noise.
- **Grain by tone** (under Film grain) sets how much grain each range takes, 0 to 2: **Shadows** (strongest at a quarter brightness), **Midtones** (at half) and **Highlights** (at three quarters). **Grain size** is the specks' size in screen pixels, 1 to 4. The defaults (midtones 1, the others 0, size 1.5) are the grain as it always was. Colorists often turn the midtones down and the shadows and highlights up, so the middle of the picture stays clean while the grain still shows.
- **Bloom** is the glow around bright things. **FXAA** smooths jagged edges.

With the PSX look on (in snow, by default), sharpen, grain, halation and FXAA are skipped so the PSX grid stays crisp.

### Sharpening by distance

Four controls set how sharp each part of the world is, by its distance from the camera:

- **Sharpen near**: the strength up close (default 0.6).
- **Sharpen far**: the strength far away and on the sky (default 0, off).
- **Near up to**: everything closer than this many blocks gets the near strength (default 8).
- **Far from**: from this many blocks on, only the far strength is left (default 40). Between the two the strength fades smoothly, so no line shows in the world. The wider the gap, the softer the change.

Strengths go from 0 to 2. At 1 the sharpening is CAS's strongest; past 1 its effect is pushed further. At 1.5 to 2, block textures start to look gritty. Set Sharpen near and Sharpen far the same to get the old, even sharpening.

Why keep the far world soft: far grass and leaves already shimmer a little as the TAA works, and sharpening makes that stronger. In a still view of the meadow (1920x1080, grass sway off), the far grass changed by 1.0 levels (of 255) per pixel from one frame to the next with sharpening off. Even sharpening raised that to 1.7 at 1 and 2.4 at 2. The default near-sharp, far-off setting kept it at 1.2.

| Near grass, 2x: off / 0.6 everywhere / by distance (default) |
|---|
| ![](colorGrading/sharpen-distance-near.jpg) |

| Far trees, 2x: off / 0.6 everywhere / by distance (default) |
|---|
| ![](colorGrading/sharpen-distance-far.jpg) |

Each pixel is judged by the nearest depth around it, so the outline of a near thing against the sky keeps a steady strength while the TAA jitters. The hand and the held item (within 1.5 blocks) get at most 0.5, whatever Sharpen near says: their few big texels gain nothing, and sharpened hard their flat faces show fine stripes. The cap fades out by 2.5 blocks, so a wall you stand against shows no line.

| The held sword, 2x: off / Sharpen near 2 with no hand cap / Sharpen near 2 (the hand capped) |
|---|
| ![](colorGrading/sharpen-hand.jpg) |

## Recipe: rich, dense film

A colorist's video ("The Color Grading Technique Big Filmmakers don't want you to know") walks through their DaVinci Resolve process for rich, dense color and a 35 mm film look. Most of it carries over to the game. **Dense film** in the preset list is their recipe in ourCraft's controls; add the grain below for the whole thing.

![Neutral and Dense film](colorGrading/dense-film-vs-neutral.jpg)

Left Neutral, right Dense film: the meadow, the dry plain, and a low sun (day time 0.46) looking into it. 1920x1080 each, shown at half size.

What they do, in order, and where it is in ourCraft:

| Their step | In ourCraft | |
|---|---|---|
| Shoot 1.4 to 1.7 stops over-exposed, the subject well lit | **Exposure** (Balance) | Skip it. A camera is over-exposed so its shadows have less sensor noise; the game has no noise, so more exposure only washes the picture out (below). |
| Camera white balance 4600 K under 5600 K lights, so the footage comes in a little cool, to be warmed later | **Temperature** (Balance) or **Warmth** (Look) | Done with settings. The preset adds Warmth +0.05. |
| Set the project to Rec.709 so the colors match the screen | nothing | The game already draws in sRGB, which has Rec.709's colors. |
| Apply their "one-click" LUT | a Look preset | The video doesn't show what their LUT does, so the steps below stand in for it. |
| **Highlights -50**: pull the brightest parts down | **Shoulder** -0.25, **Highlights (gain)** -0.05 | Done with settings. Resolve's Highlights rolls off the top of the picture, which is what the shoulder does. |
| **Gamma up**: bring light back into the middle, which fades the contrast | **Midtones (gamma)** +0.08 | Done with settings. |
| **Lift down a little, lower the shadows**: contrast back, "dense" | **Shadows (lift)** -0.03, **Toe** +0.4 | Done with settings. The deep toe (with print film's curve, below) is where most of the density comes from. |
| Warm it up or cool it down with the white balance if needed | **Warmth** | Done with settings. |
| (Not a step in the video, but the "density" they talk about.) Saturated colors darker, as on film | **Density** 0.4 | New. Their curve steps give density in the tones; this gives it in the colors. |
| (Their second look, "35 mm film", whose steps aren't shown.) Print stock's curve and halation | **Print film** 0.5, **Halation** 0.5 | New. What film emulations usually add; see [Print film and halation](#print-film-and-halation). |
| **Color Boost -2**: mute the dull colors | **Color boost** -0.5, **Look saturation** 0.85 | Color boost is new. |
| **Hue vs Sat**: eyedrop red and raise it, so one color pops while the rest stay muted ("one or two colors") | **Pop color 1** red-orange, 0.6, width 60; pops 2 and 3 for more colors | New. |
| **Grain**: medium size, opacity up, much less in the midtones, more in the shadows and highlights | **Film grain** 0.4; **Grain by tone**: shadows 1.2, midtones 0.3, highlights 1, size 2 | Grain by tone is new. Resolve's grain "texture" control has no match; the size does most of that. |
| More grain on close-up lenses, less on wide ones | nothing | The game's camera is one lens. |

| Film grain 0.4 as it was (left) and by tone (right), 2x on the trees and sky |
|---|
| ![](colorGrading/dense-film-grain.jpg) |

The trunks (mid grey) are cleaner on the right, while the sky and the dark soil keep their grain.

| Dense film (left) and with Exposure 1.4, their over-exposure step (right) |
|---|
| ![](colorGrading/dense-film-exposure.jpg) |

With Exposure 1.4 the picture is brighter and paler, the opposite of dense. Leave the exposure where the balance puts it.

To make it yours: pick **Dense film**, then use **Pop colors 2 and 3** on the other colors you care about (blue for the sea, green to keep the grass lively), and add the grain from the table. The preset's colors are muted against the saved settings' base adjustments (vibrance 1.56), which are very colorful; with plainer base settings, Look saturation 0.95 to 1 may suit it better.

What it can't do yet: **gamut compression** (keeping very saturated light from clipping to flat color).

## For scripted screenshots

`OURCRAFT_CC` sets any of these for one run without touching saved settings, for example `OURCRAFT_CC="preset=3,grain=0.3"`. The names are listed in `include/gameLayer/rendering/colorCorrection.h`, and `preset` takes the preset's number (0 Neutral to 9 Muted, vivid accents). A per-channel control's name sets all three channels, and with R, G or B after it, one channel: `OURCRAFT_CC="lookContrastB=0.5,shadowsB=0.07"`. `sharpen` sets near and far alike; `sharpenNear`, `sharpenFar`, `sharpenNearDistance` and `sharpenFarDistance` set them one at a time. A hue curve's point is `hue`, `sat` or `lum` and the color's name: `OURCRAFT_CC="satGreen=0.6,lumBlue=-0.5,hueYellow=10"` (Red, Orange, Yellow, Green, Cyan, Blue, Purple, Magenta). A pop color is `pop` (or `pop1`), `pop2` or `pop3` followed by `Amount`, `Width`, `R`, `G` or `B`: `OURCRAFT_CC="preset=8,pop2Amount=0.6,pop3Amount=0.6"`. `throughHaze=0` turns See through haze off. `nightGrade=0` turns the night grade off; `nightSaturation`, `nightVibrance`, `nightGamma`, `nightWarmth` and `nightExposure` set its controls. `OURCRAFT_F6_SCROLL=640` (pixels) scrolls the F6 panel that far down and opens its folded parts, for a picture of the panel. The Dense film recipe with its grain: `OURCRAFT_CC="preset=8,grain=0.4,grainShadows=1.2,grainMidtones=0.3,grainHighlights=1,grainSize=2"`.

## Credits

The color correction, sharpening (AMD's CAS), chromatic aberration and film grain follow Garrett Gunnell's [AcerolaFX](https://github.com/GarrettGunnell/AcerolaFX) (MIT).
