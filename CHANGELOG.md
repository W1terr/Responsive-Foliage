# Changelog

## 1.0.2

- Unique and quest trees are left alone: the Gildergreen in Whiterun (and its sapling), the Eldergleam, the Ancestor Glade trees, and any tree placed persistent or held by a quest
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
