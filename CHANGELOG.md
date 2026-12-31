# Changelog

## 2.2

New
- Grass Of The Cities support, both the pre-baked and the individual version: the grass bends where someone walks, the sunflowers bend and lean away like branches
- Whiterun True Grass support

## 2.1.2

Fixed
- Twisted forearms, or hands staying behind while the arms move, during the walk-through animation (until you re-equipped your clothes)

## 2.1.1

Changed
- The walk-through animation now goes by how high the plants around you really are. Branches of trees, hanging vines and bushes about as tall as you: the arm comes up to shield your face. Bushes and plants around your hips or chest: the hands push them aside low. Anything lower (mountain flowers, small ferns, low tundra shrubs): no animation and no slowdown. What counts is where most of the leaves around your body end in the plant's own mesh, so a few flower tips sticking out don't set it off, and replaced plants go by their new height
- Once the arm is up in a tall bush it stays up until you are out of it

## 2.1

New
- Arrows and bolts move plants: one flying through a bush or tree pushes the branches near its flight aside for a moment and knocks a leaf or two off, and where it lands in a plant a few leaves fly. Lighter than a spell. Exploding bolts blow the plants around them away like a fireball. Anyone's arrows; arrows already stuck in the ground or lying around are left alone (menu: Swings, shouts, spells and arrows: Arrows)
- Dragons move plants: the wind of their wings blows the plants under them away with every wing beat while they take off, hover and land (more the lower they fly, a little when they glide past low), and a landing presses everything around flat for a moment, shakes leaves loose and brings the snow down from snowy branches. Their fire and frost breath is a wide stream that holds the branches it pours through pushed aside for as long as it is on them, their fireballs burst in the plants like a spell, and their shouts reach farther and down from the air (menu: Dragons). Vanilla, Dragonborn and modded dragons (any race with the ActorTypeDragon keyword or that flies)

Changed
- Spells, arrows and dragons share one search for the plants around you, done at most once a frame, and only while something is flying past (arrows stuck in the ground cost nothing)

Fixed
- Skyrim Flora Overhaul pines no longer bend over as a whole: its small pines (and their snow versions) are 950 units tall, just under the tree height limit (Tallest tree, 1000), so they leaned like young trees. Needle trees (pine, spruce, conifer, cedar, larch, hemlock) taller than 750 now only part their branches, like big trees; young pines and spruces still lean. Vanilla's small pine counts too
- Skyrim Flora Overhaul's small pine (and its snow version) no longer turns as a whole when you push its branches: all its needles are one connected mesh from the ground to the top, so the whole crown was one branch bending from its foot. A tree crown built as one piece wrapped around the trunk is now cut by place, in height bands and sectors around the trunk, and each part bends out from the trunk at its own height; the needles close to the trunk stay
- Includes 2.0.1: no more game freezes near plants with ENB frame generation and other setups that share the graphics context

## 2.0.1

Fixed
- Game freezes near plants with some graphics setups (reported with ENB frame generation on NVIDIA): since 1.4 a bent plant rewrote its vertex buffer in place every frame, through the game's graphics context, which other threads (frame generation, upscalers) use too, and the driver could stop the game there waiting for the GPU. Bent plants now get a new buffer again, the way they did before 1.4, which never waits for the GPU

## 2.0

New
- Walking through tall bushes, young trees and low branches (leaves around your hips and chest) with your weapon put away, you hunch forward and part them. Under tree branches and hanging vines the arm on their side comes up to shield your face (the left arm for branches on your left, the right arm for branches on your right); through bushes and other plants your hands push them aside low. Going from one to the other, or the branches moving to your other side, the pose turns smoothly into the new one. Only the upper body is animated, over your own walk or run (any animation mod), and it stays in step with your legs: the arms swing with your own steps and follow your pace. It fades in and out; not while sneaking, sprinting, riding or swimming. With a torch in your left hand that arm is left alone and branches on either side are shielded with the right arm. The animations are Meshes\ResponsiveFoliage\Animations\branches.hkx (made with the left arm up; the mirror image is made in game) and plants.hkx (any Skyrim SE walk cycle made on the vanilla or XPMSE skeleton can replace them; with one missing the other plays for all foliage)
- You walk a little slower through them: 15% with your weapon put away, 5% with a weapon or spell out or in a fight (menu: Walking through)
- Spells move plants: a fireball, ice spike or any other spell flying past or through a bush or tree pushes the branches near its path aside for a moment; they whip back and swing past rest, and a few leaves fly off along the spell's flight. Streams of flames or frost hold the branches they pour through pushed aside, swaying, for as long as they stay on them, wherever they are aimed. Where a spell bursts or hits, the plants around are blown away from it (more for spells that explode, like a fireball), leaves fly outwards, snowy plants drop their snow, and the closest rustle. Anyone's spells, not arrows or shouts (menu: Swings, shouts and spells: Spells, Spell strength)

Fixed
- Whole trees no longer bend and wobble when you touch them (WardenWood and other tree mods whose trunk isn't called "bark" or "trunk"): the trunk was taken for a branch, bent from near its foot and carried every branch and needle with it. In trees a solid mesh (needles and leaves are cut-out cards, trunks never are) that holds a trunk standing on the ground now counts as bark whatever it is called, so the trunk stays and only the branches bend. Small solid bits on trees (Nature of the Wild Lands' bark knots) stay as they were
- The thinner WardenWood pines no longer bend over from their foot and leave their branches behind: their roots reach far below the trunk, so the trunk didn't seem to stand on the ground and wasn't found. A tall upright piece starting at the tree's foot now counts as the trunk however deep the roots go
- Pine branches no longer swing backwards (Happy Little Trees, the game's own pines and other trees whose branches are needle cards growing straight out of the trunk): a branch bent from its point nearest the tree's foot, which on a drooping branch is its low outer tip, so the tip stayed while the end at the trunk came off it. In trees, a branch up in the crown that doesn't hang on a bark branch now bends as one from its end nearest the bark, where it grows out of the trunk. Branches with no bark near them, bushes, ferns and other plants are unchanged
- Shouts now part the branches of the plants they reach too, pushing them away from the one shouting before they spring back, instead of only swaying whole plants
- The leaves of trees and bushes no longer stop fluttering in the wind while you touch their branches (they moved again once you walked away): the copies of the plant's meshes the mod draws while branches part lost the plant's fade node, where the game reads the leaf wind from. They keep it now, and the leaves of a touched plant no longer flicker while you stand in it: the game's leaf flutter takes each leaf's timing from where it sits, so every leaf the mod moved changed its timing every frame. Moved leaves now keep the timing of where they grew
- Hanging ivy that another mod put in place of a different plant now moves: High Quality Ivy Replacer turns the Reach cliff ferns (TreeReachFern01-03) into ivy hanging from beams and walls, and they were left still as cliff ferns, because only the file name was asked. A model hanging from its top now also counts when most of it is cut-out leaves whose mesh or texture is named for ivy, vines or creepers. Cliffs, cave walls and ruins with a few ivy cards on them stay still, and so do the game's own cliff ferns
- Trees with ivy in their model name are no longer taken for ivy on a wall (every piece of them, the trunk too, swung from its top). Only ivy that hangs or lies flat against a wall counts as wall ivy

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
