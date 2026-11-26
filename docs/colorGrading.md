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
   |                       saturation  (its warmth and tint go into step 1's white balance)
   v
 4. Lens and finish        film grain, vignette, then FXAA and sharpening; aberration is read first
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
- **Film grain** is soft grey specks about 1.5 pixels across, a new pattern 24 times a second (film's rate). It is strongest in the mid tones, with none on pure black or white. 0.2 to 0.4 gives texture without noise.
- **Bloom** is the glow around bright things. **FXAA** smooths jagged edges.

With the PSX look on (in snow, by default), sharpen, grain and FXAA are skipped so the PSX grid stays crisp.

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

## For scripted screenshots

`OURCRAFT_CC` sets any of these for one run without touching saved settings, for example `OURCRAFT_CC="preset=3,grain=0.3"`. The names are listed in `include/gameLayer/rendering/colorCorrection.h`, and `preset` takes the preset's number (0 Neutral to 7 Black and white). A per-channel control's name sets all three channels, and with R, G or B after it, one channel: `OURCRAFT_CC="lookContrastB=0.5,shadowsB=0.07"`. `sharpen` sets near and far alike; `sharpenNear`, `sharpenFar`, `sharpenNearDistance` and `sharpenFarDistance` set them one at a time.

## Credits

The color correction, sharpening (AMD's CAS), chromatic aberration and film grain follow Garrett Gunnell's [AcerolaFX](https://github.com/GarrettGunnell/AcerolaFX) (MIT).
