# Changelog

## 1.4

Performance
- No more short freeze the first time you walk into a tree or bush: splitting a model into its branches and working out how its leaves hang on them (up to 60 ms for a big tree) now runs in the background while you play, and the plant starts parting a moment later
- Every later touch of a plant of the same model is quick too: that work is kept per model instead of done again on each touch (a big pine took up to 20 ms each time)
- Bent plants no longer get a new vertex buffer from the graphics driver every frame: each one keeps its buffer and rewrites it, and only the vertices that moved since the last frame are written again
- Bending math without library trigonometry for every vertex (same shapes, a fraction of the time)
- Less work per frame near animated trees (Nature of the Wild Lands and other trees that sway with bones): while none of their branches are bent, the game's own tree is shown and sways by itself; the mod's copy is swapped in only while someone pushes the branches

Fixed
- Crash when a footprint or blood decal landed on a plant while its branches were parting (Dynamic Footprints and similar mods, seen on bushes and on Nature of the Wild Lands animated trees): the plant's moving copy had no triangle data for the game's decal code. The copies now carry it, and none of the mod's copies (animated trees included) take decals at all

## 1.3

New
- Nearby plants page: the plants around you that the mod moves, nearest first. "Ignore this one" leaves that one plant alone, "Ignore all like it" every plant of the same object, everywhere. Ignored plants are listed at the bottom with "Use again". Saved in ResponsiveFoliage_User.json
- Performance monitor (Troubleshooting): a small readout in the top left corner of the screen with the time the mod takes per frame (average of the last second, slowest frame of the last 5 seconds, share of the whole frame), split into finding plants, leaning, branches and snow/sounds

Fixed
- Houses and places built in trees no longer move (Riverside Treehouse: its house leaned when you walked inside because its model is called "treeHouse"). Models named like buildings (house, cabin, tower, platform, ladder, stairs...) and models with built parts (walls, floors, roofs, pillars, planks) are left alone

## 1.2

New
- Nirnroots react: the game's nirnroots, Crimson Nirnroots, picked ones and mods' own (anything with "nirnroot" in its model path). They count as Harvestable plants; their roots under the ground stay put

Fixed
- Rocks that are part of a tree's model (the boulder Reach trees grow out of, also in Subdivide and Smooth) no longer bend or tilt with the tree. Any solid part drawn with a rock, cliff, dirt or stone texture stays still
- WiZkiD's European Spindle bushes didn't react ("rope" was found inside "European")
- Very small plants down to 15 units tall react too (WiZkiD's Tundra Tornado)
- Trees whose meshes are stored lying down or Y-up and stood up by their node (Blubbo's Reach trees, Lux Via's Markarth entrance trees) no longer turn when you touch the bark: their trunk is found by the tree's real up, so it stays and only the branches bend

## 1.1

New
- Branches move like real ones, with weight: they ease into a push and are carried along the way you walk, and once you're past they swing back past where they grew and settle, instead of snapping straight. Small blades and loose leaves swing back the same way
- Hanging moss, vines and roots swing from where they hang, away from whoever brushes them, and sway back (new kind Hanging vines and roots)
- Ivy on walls (the game's ivy and flat wall vines): its leaves lift off the wall where someone brushes past, swing a little along the way they walk and settle back (new kind Ivy on walls). Walls and fences built with ivy on them stay still
- Six new leaf rustles, a little quieter, played at random (never the same one twice in a row) and at slightly different volumes, so walking through plants sounds less repetitive. Branch cracks vary in volume too
- Play sounds checkbox in the Sounds section turns every sound of the mod off
- Plants with their own model names are found by their model: anything that sways in the wind like the game's plants and has cut-out leaves or blades reacts, even with no plant word in its path (3D Trees and Plants, other plant mods). Clutter, cloth and other swaying props stay out
- Nature of the Wild Lands oaks, alders, elms, beeches, conifers, elderberries and raspberries are now known as young trees and bushes

Changed
- Witcherun's hedges (Elrian's witcher_plants_srt hedges) are left alone, in Witcherun and in any other mod that uses them, also under another mesh path (found by their textures)
- Other hedges and long rows of bush no longer tilt whole: only their leaves part
- Persistent trees with a script placed on them (quest and scene trees) stay still. Scripts other mods put on ordinary plants while you play don't count, and harvestable plants with scripts still move
- Less shimmer on moving branches under TAA, and branches settle fully before the game's own mesh takes over again
- Less work per scan and when a tree's branches are first copied

Fixed
- Leaf clusters and twigs a little away from their branch stayed behind when it moved, floating where it had been. They now move with the nearest branch
- Big trees whose trunk is built from two or more pieces (many Nature of the Wild Lands spruces, pines, birches, aspens, beeches, oaks) bent over as a whole when you touched the trunk. Upper trunk pieces and thick boughs now stay put like the trunk, only thinner branches bend, and leaning on a trunk no longer rustles
- Plants whose records have wrong object bounds (Blubbo's Markarth trees) didn't move: when the bounds don't fit the model, the model is measured. Leafy trees with "dead" in their name move too, and meshes stored at a different scale (scaled by their node) are split into leaves and branches at the right size
- Rocks, cliffs, streams, ponds and mountain trims could move (vanilla gives them Editor IDs like TundraStreamBend01PineForest02). Statics no longer go by Editor ID, and anything mostly made of rock, dirt or cliff textures, or with a water surface, never moves
- Fallen branches, branch piles, debris and snow mounds no longer move
- Since 1.0.2, plants placed as persistent references didn't react: many plants added by city, location and worldspace mods (JK's Skyrim, Witcherun's rhododendrons and others) and some vanilla shrubs and small pines stayed still. Only plants held by a quest are left alone now
- WiZkiD's Bermuda Buttercup was taken for mud ("bermuda") and didn't move

## 1.0.2

- Unique and quest trees are left alone: the Gildergreen in Whiterun (and its sapling), the Eldergleam, the Ancestor Glade trees, and any tree held by a quest
- Fixed: plants from mods whose records have no object bounds (like Grumbledook's sword fern variants) didn't react. Their size is now measured from the model
- Detailed log now lists every plant right next to you once, with whether it moves and, if not, why

## 1.0.1

- Fixed: wide bushes like TreePineShrub02 didn't move at all. Bushes and plants wider than Widest plant now part their branches around you (without leaning)
- Widest plant tooltip updated in all languages

## 1.0

First release.

- Bushes, young trees, ferns and small plants lean away from you, your horse, NPCs, creatures and dead bodies, and spring back up
- Branches and leaves part around the body and close behind it, also on animated (wind-swaying) plants
- Falling bits of the plant's own leaves and petals, snow shaken off snowy branches
- Weapon swings and shouts sway nearby plants and shake a few leaves off
- Leaf rustles and twig cracks while leaves really touch the body
- SKSE Menu Framework page in 14 languages; settings in Data\SKSE\Plugins\ResponsiveFoliage_User.json
