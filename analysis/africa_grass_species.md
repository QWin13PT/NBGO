# Grasses of MGSV's Africa map: what grows there, for ADR-0065 species (research 2026-10-25)

The human: "it looks too generic grass and equal all around, with no diversity in size, and shape. Research what type of
grass those locations have and do it".

## Where the map is

- The game's Africa map is the **Angola–Zaire border region** (1984). The Metal Gear wiki calls it "possibly modeled after part of the Katanga Province"; that is fan inference, not an official statement.
- The okapi suggest the Kiziba Camp, Bwala ya Masa and Mfinda part may sit near the Ituri rainforest (fan inference).
- No developer source names the real biomes. So the plants below are those of the real belt the map stands for: the Congolian forest–savanna mosaic of northern Angola / southern Congo, with miombo woodland patches and river swamps.

## What grows there (sources at the end)

| Plant | Where | Size and shape (sources' ranges) | Look |
|---|---|---|---|
| **Hyparrhenia** (thatching / red grass: *H. rufa*, *H. confinis*) | the main tall grass of the savannas | dense tufts; stems 0.3–3.5 m (tussock form 1–2 m); leaves 30–60 cm x 2–8 mm, arching | heads are paired racemes with red-brown hairs and reddish spatheoles 3–5 cm; tawny-red when dry |
| **Andropogon** (*A. schirensis*) | savannas, with Hyparrhenia | stems 0.4–2.5 m; leaves 9–70 cm x 2–12 mm; fibrous base | two racemes per stem, paired, 5–25 cm (a "V") |
| **Loudetia** (*L. simplex*) | waterlogged drainage lines (dominant there), poor soils | dense tuft 0.3–1.5 m; mostly basal leaves 10–30 cm x 2–5 mm | open panicle 10–30 cm, spikelets 8–13 mm, awns 25–50 mm |
| **Imperata** (*I. cylindrica*, cogon) | the first grass back on disturbed ground (cut, burnt, grazed): tracks, camps | 0.2–3 m (typically up to 1.5 m); stiff upright leaves | dense white silky cylindrical plume |
| **Phragmites** (*P. mauritianus*, lowveld reed) | river and swamp margins | reed stems 2–8 m; leaves 25–75 cm x 6–40 mm | open, dense panicle 30–50 cm |
| **Papyrus** (*Cyperus papyrus*) | permanently flooded swamps, near-monoculture stands (Cuanza, Luando) | up to 5 m; leafless triangular stems | an umbrella of thin rays at the top |
| **Typha** (*T. capensis*, bulrush) | swamp margins | 1.5–4 m; strap leaves, bluish-grey to green | brown cylindrical spike (yellow at first) |
| *Echinochloa stagnina* | margins, in water | floating grass mats | not modelled (low mats; Fox's flat water plants already stand in) |

The game's frame (africa_water) is a shallow flooded channel with grassy banks. From the water outwards:
- papyrus / Typha in the water;
- Phragmites on the margins;
- Loudetia on the wet flats;
- Hyparrhenia / Andropogon savanna on drier ground;
- Imperata on tracks and around camps.

Measured sizes are ranges across floras and regions. The prototype uses values inside them, scaled for the game (the reeds' upper end is cut, so they do not tower over the camera).

## Broadleaf undergrowth (research 2026-10-25, for ADR-0065 amendment 4)

| Plant | Where | Size and shape | Notes |
|---|---|---|---|
| **Aframomum** (wild ginger / cardamom) | giant forest herbs of clearings, roadsides, river and stream sides, light gaps; one record: 3 m, 20 m from the Sangha river bank in seasonally flooded forest | leafy shoots 1.5–4 m (*A. angustifolium*, native to Angola and Congo) | broad leaves in two rows along the shoot; leaf sizes not found for the Angolan species, so the prototype uses ginger-like 30 x 6 cm |
| **Bracken** (*Pteridium aquilinum*, subsp. *centrali-africanum*) | open, disturbed, well-drained ground, full sun; spreads after fire (its rhizomes resprout first) | plants 1.2–2.5 m; fronds about 80 x 45 cm | stiff when mature; browns when dry |
| **Geoxylic suffrutices** ("underground trees": *Parinari capensis*, *Syzygium guineense* subsp. *huillense*, *Cryptosepalum*) | central and eastern Angola grasslands, co-dominant with the grasses (at least 5.6 % of Angola) | short-lived leafy shoots from big underground wood: low shrubs | the prototype uses 25–60 cm shoots with leathery broad leaves |

A swamp fern (*Thelypteris interrupta*) was looked for but not confirmed for the area, so it is not modelled. Forbs such as *Commelina* were not researched.

Sources:
- [Aframomum (Sangha records)](https://aframomum.myspecies.info/node/2595)
- [POWO: Aframomum angustifolium](https://powo.science.kew.org/taxon/urn:lsid:ipni.org:names:871829-1/general-information)
- [Fernkloof: Pteridium aquilinum](https://fernkloof.org.za/index.php/all-plants/plant-families/item/pteridium-aquilinum)
- [PROTA: Pteridium aquilinum](https://uses.plantnet-project.org/en/Pteridium_aquilinum_(PROTA))
- [Geoxylic suffrutices of Angola (Meerts 2017)](https://dipot.ulb.ac.be/dspace/bitstream/2013/259245/3/Meerts2017geoxylic.pdf)
- [Cusseque woody flora (Check List 13(1))](https://checklist.pensoft.net/article_preview.php?id=19632)

## How the prototype uses it (ADR-0065 amendment 2)

- Each Fox grass copy becomes one species. The pick scores the ground field (water depth, wetness, harsh ground, tracks) with a slow per-species "stand" noise, so stands form instead of a mix.
- Each species has its own shape: leaf count / length / width / droop, how far leaves arch outwards from the tuft, flowering stems (count, height), heads (count of racemes or rays, length, spread, droop) and colours (leaf, dry, stem, head).
- Clumps vary in size and split into 1–3 tufts.

## Sources

- [Metal Gear Wiki: Angola-Zaire border region](https://metalgear.fandom.com/wiki/Angola-Zaire_border_region)
- [Northern Congolian forest–savanna mosaic (Wikipedia)](https://en.wikipedia.org/wiki/Northern_Congolian_forest%E2%80%93savanna_mosaic): perennial grasses Andropogon, Hyparrhenia, Loudetia
- [Cuango IBA, Angola (BirdLife)](https://datazone.birdlife.org/site/factsheet/cuango-iba-angola): Hyparrhenia, Andropogon, Trachypogon, Loudetia; miombo patches
- [Southern Congolian forest-savanna (One Earth)](https://www.oneearth.org/ecoregions/southern-congolian-forest-savanna/): Andropogon schirensis, Hyparrhenia confinis, Pennisetum unisetum
- [Caconda IBA, Angola (BirdLife)](https://datazone.birdlife.org/site/factsheet/caconda-iba-angola): drainage lines, Loudetia simplex dominant
- [Cuanza freshwater ecoregion (FEOW)](https://www.feow.org/index.php/ecoregions/details/551): Cyperus papyrus, Typha capensis, Phragmites mauritianus, Echinochloa stagnina
- [Quiçama IBA](https://datazone.birdlife.org/site/factsheet/quiçama-iba-angola), [Luando Strict Nature Reserve IBA](https://datazone.birdlife.org/site/factsheet/luando-strict-nature-reserve-iba-angola): papyrus swamps, Typha / Echinochloa / Phragmites margins
- [Cyperus papyrus (Wikipedia)](https://en.wikipedia.org/wiki/Cyperus_papyrus), [POWO: Cyperus papyrus](https://powo.science.kew.org/taxon/330934-2): up to 5 m; native to Angola
- [Hyparrhenia rufa (Wikipedia)](https://en.wikipedia.org/wiki/Hyparrhenia_rufa), [Tropical Forages: H. rufa](https://apps.lucidcentral.org/tropical_forages/pdf/hyparrhenia_rufa.pdf), [Colplanta: H. rufa](https://colplanta.org/taxon/urn:lsid:ipni.org:names:405583-1/general-information)
- [Kew GrassBase: Loudetia simplex](https://www.kew.org/data/grasses-db/www/imp06070.htm), [Grasses of Africa (Naturalis)](https://grasses-africa.linnaeus.naturalis.nl/linnaeus_ng/app/views/species/taxon.php?id=54395)
- [Kew GrassBase: Phragmites mauritianus](https://www.kew.org/data/grasses-db/www/imp07988.htm), [PROTA: P. mauritianus](https://uses.plantnet-project.org/en/Phragmites_mauritianus_(PROTA))
- [SANBI: Typha capensis](https://pza.sanbi.org/node/11082)
- [Imperata cylindrica (Wikipedia)](https://en.wikipedia.org/wiki/Imperata_cylindrica)
- [Kew GrassBase: Andropogon schirensis](https://www.kew.org/data/grasses-db/www/imp00521.htm)
