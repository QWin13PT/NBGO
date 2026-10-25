#ifndef MGSVCS_GRASS_SPECIES_H
#define MGSVCS_GRASS_SPECIES_H

// ADR-0065: the species table and the default settings of our grass, shared by the plugin (mgsvcs_grass.h) and the
// offline test (tests/emu/grass_place_emu.cpp), so both draw the same plants. Plants and sources:
// analysis/africa_grass_species.md. Layouts: Species in src/shaders/custom/grass_blades.hlsl (13 x float4 per row),
// cGrassPlace in src/shaders/common/grass_place.hlsli, cBlades in grass_blades.hlsl, cField in ground_field_cs.hlsl.

// The species of the Angola-Zaire border region (Species in grass_blades.hlsl, 13 x float4 each). Sizes inside the
// floras' ranges; colours are albedo (sRGB-encoded, as Fox's G-buffer stores it).
static const float kGrassSpecies[][52] = {
    // Hyparrhenia (thatching / red grass): the tall savanna tussock; arching leaves, stems with paired red-brown racemes
    { 300, 0.50f, 1.00f, 0.006f, 0.60f, 0.55f, 14, 1.10f, 2.10f, 0.004f, 4, 0.11f, 0.90f, 0.007f, 0.55f, 3,
      0.14f, 1.00f, 0.30f, 0.55f, 0.40f, 0.44f, 0.24f, 0, 0.66f, 0.47f, 0.27f, 1.0f, 0.54f, 0.48f, 0.30f, 0,
      0.54f, 0.28f, 0.16f, 0.35f, 0.35f, 0.30f, 0, 0, 0.6f, 0.4f, 1.0f, 18.0f,
      0, 0, 0, 0,  0, 0.35f, 0, 0 },
    // Andropogon schirensis: broader leaves, stems ending in a V of two racemes
    { 260, 0.30f, 0.65f, 0.009f, 0.50f, 0.40f, 8, 0.80f, 1.70f, 0.004f, 2, 0.16f, 0.25f, 0.005f, 0.32f, 3,
      0.12f, 1.00f, 0.30f, 0.55f, 0.38f, 0.44f, 0.26f, 0, 0.68f, 0.57f, 0.36f, 1.0f, 0.50f, 0.46f, 0.32f, 0,
      0.60f, 0.55f, 0.42f, 0.4f, 0.30f, 0.30f, 0, 0, 0.6f, 0.4f, 0.6f, 12.0f,
      0, 0, 0, 0,  0, 0.35f, 0, 0 },
    // Loudetia simplex: short dense basal tufts on wet drainage flats, thin stems with an open panicle of long awns
    { 320, 0.18f, 0.40f, 0.005f, 0.55f, 0.65f, 4, 0.50f, 1.00f, 0.0025f, 5, 0.09f, 0.45f, 0.0025f, 0.50f, 4,
      0.10f, 1.00f, 0.35f, 0.65f, 0.40f, 0.45f, 0.27f, 0, 0.71f, 0.63f, 0.44f, 1.0f, 0.54f, 0.50f, 0.34f, 0,
      0.62f, 0.49f, 0.34f, 0.4f, 0.62f, 0.20f, 0, 0, 0.5f, 0.6f, 0.9f, 10.0f,
      0, 0, 0, 0,  0, 0.45f, 0, 0 },
    // Imperata cylindrica (cogon): disturbed ground; stiff upright leaves in scattered shoots, white silky plumes
    { 260, 0.40f, 0.90f, 0.012f, 0.25f, 0.22f, 3, 0.50f, 1.00f, 0.003f, 10, 0.08f, -1.0f, 0.009f, 0.12f, 5,
      0.30f, 1.00f, 0.30f, 0.60f, 0.38f, 0.47f, 0.25f, 0, 0.69f, 0.61f, 0.42f, 1.0f, 0.50f, 0.49f, 0.36f, 0,
      0.84f, 0.83f, 0.78f, 0.6f, 0.45f, 0.50f, 0, 0, 0.7f, 3.0f, 0.45f, 8.0f,
      0, 0, 0, 0,  0, 0.30f, 0, 0 },
    // Phragmites mauritianus (lowveld reed): river margins; tall canes, long broad arching leaves, big drooping plumes
    { 200, 0.60f, 1.40f, 0.022f, 0.80f, 0.55f, 16, 2.20f, 3.60f, 0.012f, 6, 0.32f, 0.65f, 0.010f, 0.50f, 3,
      0.30f, 1.00f, 0.25f, 0.40f, 0.34f, 0.42f, 0.24f, 0.50f, 0.60f, 0.53f, 0.37f, 0.6f, 0.52f, 0.50f, 0.37f, 0,
      0.46f, 0.37f, 0.32f, 0.5f, 0.85f, 0.18f, 0.0f, 0.30f, 0.3f, 0.2f, 1.0f, 15.0f,
      0, 0, 0, 0,  0, 0.30f, 0, 0 },
    // Cyperus papyrus: permanent shallow water, near-pure stands; leafless stems, umbrellas of thin drooping rays
    { 0, 0, 0, 0, 0, 0, 10, 2.00f, 3.40f, 0.018f, 20, 0.50f, 0.90f, 0.012f, 1.30f, 1,
      0.40f, 0.90f, 0.20f, 0, 0.32f, 0.43f, 0.22f, 0, 0.50f, 0.50f, 0.32f, 0.3f, 0.33f, 0.43f, 0.22f, 0,
      0.38f, 0.48f, 0.24f, 0.5f, 0.97f, 0.06f, 0.08f, 0.60f, 0.1f, 0.1f, 1.2f, 20.0f,
      0, 0, 0, 0,  0, 0, 0, 0 },
    // Typha capensis (bulrush): swamp margins; upright bluish-grey strap leaves, brown cylindrical spikes
    { 120, 1.20f, 2.10f, 0.015f, 0.20f, 0.15f, 3, 1.50f, 2.40f, 0.006f, 1, 0.20f, -1.0f, 0.026f, 0.0f, 4,
      0.25f, 0.90f, 0.25f, 0.30f, 0.40f, 0.45f, 0.34f, 0, 0.60f, 0.55f, 0.39f, 0.6f, 0.42f, 0.45f, 0.33f, 0,
      0.30f, 0.19f, 0.11f, 0.1f, 0.92f, 0.10f, 0.0f, 0.40f, 0.2f, 0.2f, 0.8f, 12.0f,
      0, 0, 0, 0,  0, 0.15f, 0, 0 },
    // understory (amendment 4): Aframomum (wild ginger): leafy shoots by rivers and in clearings, broad leaves two-ranked
    { 0, 0, 0, 0,  0, 0, 7, 0.90f,  2.00f, 0.012f, 8, 0.32f,  0.35f, 0.065f, 1.15f, 2,
      0.15f, 0.80f, 0.30f, 0,  0.24f, 0.37f, 0.14f, 0,  0.45f, 0.42f, 0.22f, 0.4f,  0.28f, 0.38f, 0.16f, 0,
      0.25f, 0.38f, 0.15f, 0.45f,  0.80f, 0.25f, 0, 0,  0.3f, 0.2f, 1.0f, 10.0f,
      0, 1.0f, 0.75f, 0.12f,  1, 0, 0, 0 },
    // understory: bracken (Pteridium aquilinum): open, disturbed, burnt ground; arching fronds of pinnae, rusty when dry
    { 0, 0, 0, 0,  0, 0, 6, 0.60f,  1.30f, 0.005f, 12, 0.17f,  0.25f, 0.035f, 1.35f, 2,
      0.20f, 0.80f, 0.30f, 0,  0.30f, 0.41f, 0.15f, 0,  0.52f, 0.33f, 0.16f, 0.9f,  0.32f, 0.36f, 0.18f, 0,
      0.31f, 0.42f, 0.16f, 0.4f,  0.35f, 0.30f, 0, 0,  0.7f, 0.9f, 0.9f, 12.0f,
      0, 0.55f, 0.70f, 0.55f,  1, 0, 0, 0 },
    // understory: geoxylic suffrutices ("underground trees": Parinari, Syzygium, Cryptosepalum): low woody shoots,
    // leathery broad leaves
    { 0, 0, 0, 0,  0, 0, 8, 0.25f,  0.60f, 0.006f, 6, 0.10f,  0.10f, 0.045f, 0.90f, 3,
      0.25f, 0.85f, 0.30f, 0,  0.34f, 0.42f, 0.20f, 0,  0.50f, 0.40f, 0.24f, 0.5f,  0.40f, 0.30f, 0.22f, 0,
      0.33f, 0.43f, 0.21f, 0.3f,  0.25f, 0.25f, 0, 0,  0.8f, 0.3f, 0.9f, 9.0f,
      0, 1.0f, 0.60f, 0.05f,  1, 0, 0, 0 },
};

static const unsigned kGrassSpeciesCount = (unsigned)(sizeof(kGrassSpecies) / sizeof(kGrassSpecies[0]));
static const char* kGrassSpeciesName[] = { "Hyparrhenia", "Andropogon", "Loudetia", "Imperata", "Phragmites", "papyrus", "Typha",
    "Aframomum", "bracken", "suffrutex" };

// cGrassPlace (grass_place.hlsli) defaults: the field window (gp4) is set when the field is built.
static const float kGrassPlaceDefaults[28] = {
    1, 9.0f, 2.5f, 0.5f,          // on, patch 9 m, detail 2.5 m, noise moves the wetness by +-0.25
    0.85f, 0.70f, 1.35f, 0.20f,   // dry ground keeps 85 % at 0.7 size, wet ground 1.35, +-20 % per copy (lush: few dropped)
    0.30f, 1.0f, 0.55f, 0.35f,    // wet 30 % taller, dryness 1, tips bleached 55 %, roots 35 % darker
    0.40f, 0.90f, 0.70f, 0.60f,   // harsh ground thins 40 %, tracks 90 %; in water 70 % kept where under 60 cm (papyrus,
                                  // reeds, Typha: the species table decides which)
    0, 0, 0, 1,                   // field window (set when built), live
    0.60f, 0.25f, 0.50f, 0,       // terrain: dry grass ground 60 %, damp soil 25 % darker; wet grass half greener
    4.0f, 10.0f, 0, 0 };          // Fox's cards dissolve in from 4 m to 10 m under our plants

// cBlades (grass_blades.hlsl) defaults: a budget of 512 elements (leaves, stems, head rays) per clump, 112 of them for the
// understory companion, 4 segments; fewer leaves from 8 m, no plants beyond 35 m (Fox's cards there), at least 1.5 pixels
// wide (1 px strips break up); leaf-tip translucency 0.6, normals 80 % towards up. The species count (row 2 x) is set from
// the table.
static const float kGrassBladeDefaults[16] = { 512, 4, 112, 0, 0, 8.0f, 35.0f, 1.5f, 0, 0, 0, 0, 0.6f, 0, 0, 0.8f };

// cField (ground_field_cs.hlsl) rows 2-3: wet = 35 % / 25 % water in the near / far box, gone 2.5 m above the water,
// hollows 1 m deep; harsh: slope 0.4 (on the smoothed heights), rock 0.8, sand 0.5; track gain 2.
static const float kGrassFieldTuning[8] = { 0.35f, 0.25f, 2.5f, 1.0f, 0.4f, 0.8f, 0.5f, 2.0f };

#endif
