# media build manifest

- source: `/home/ekank/Documents/mosaico/weather/projects/pixel_weather/managed_components/espressif__esp-gsp/examples/usage/sim_bridge_media/scenes/media.json`
- gspc version: 0.13.0
- profile: sim_bridge_rgb565 (rgb565, resource_alignment=64, id=0x6942ba48)
- content_id: 0x27e58c98
- screen: 640x360 scene_id=0

## Outputs

- gsb: `media.gsb` (1020 bytes)

## Tables

- commands: 9
- state slots: 4
- binds: 3 (public: 2)
- actions: 0
- hits: 0
- visibility groups: 1
- resource refs: 5
- glyph run pool: 40 bytes
- text defaults pool: 32 bytes
- tile index: disabled
- templates: 2

## Templates

- `media_cell` (id=0): 96x80 px, viewport (0, 0, 96, 80), max_instances=14, row_height=0, item_count=0, text_slot=1
- `feed` (id=1): 180x44 px, viewport (12, 20, 180, 320), max_instances=11, row_height=44, item_count=10, text_slot=0

## Scene resource budget

- reachable resource blobs: 75136 bytes
- image payloads: 55787 bytes
- font blobs: 19136 bytes

- Resource blobs include their own headers but exclude scene GSB, bundle tables/alignment and firmware code; shared blobs must not be summed across scenes.
- Initial static decode bytes are an estimate, not measured resident or peak RAM. Exceeding the cache budget can cause eviction, not necessarily allocation failure.
- Initial visibility excludes unresolved procedural image selections; image_usage.initial_visibility_unknown_images counts them and uses.initially_visible is null for those uses.
- Different variants may be required for size, format or animation policy. Review authored uses before removing them or moving work to runtime.
- Variant hint: `/home/ekank/Documents/mosaico/weather/projects/pixel_weather/managed_components/espressif__esp-gsp/examples/usage/custom_draw/assets/placeholder.png` has 3 compiled variants (55787 encoded bytes); these are not necessarily redundant.

## Scene image usage

- cache enabled by default: true
- compiler cache budget: 0 bytes (0 = automatic)
- registered images: 3
- images referenced by scene draw commands: 3
- registered static decode bytes: 57600
- draw-reference static decode bytes: 57600
- largest registered static decode: 57600 bytes

- largest scene draw-reference static decode: 57600 bytes
- initially visible images: 2
- initial visible static decode estimate: 57600 bytes

- images with unresolved initial procedural selection: 0

Registered images are addressable by this scene, including hidden controls and template resources. Draw references include all pages, templates and selectable procedural image banks. Initial visibility uses default state, command bounds and viewport clipping before application updates; unresolved procedural selections are excluded from the initial visible set. Preparation and prefetch depend on the runtime budget and cache state. Budget retained caches, runtime images and animation/vector buffers separately; runtime_peak_bytes is measured at runtime.

## Image resources (55787 bytes payload, 56000 bytes container)

- id 2: 180x120 store bytes=46080 (82.6% of images, 1.00x raw) fmt=rgb565 cache=mmap_direct dither=off requested=generated selected_by=generated_resource hash=0xd996c43c `placeholder.png` scene_referenced=true initially_visible=true
  - candidate store: eligible, encoded=46080, decoded=46080, savings=0 (0.0%), reason=selected
- id 3: 88x48 store bytes=9216 (16.5% of images, 1.00x raw) fmt=rgb565 cache=mmap_direct dither=off requested=generated selected_by=generated_resource hash=0x06f99872 `placeholder.png` scene_referenced=true initially_visible=false
  - candidate store: eligible, encoded=9216, decoded=9216, savings=0 (0.0%), reason=selected
- id 1: 180x160 qoi bytes=491 (0.9% of images, 0.01x raw) fmt=rgb565 cache=decode_lru dither=off requested=generated selected_by=generated_resource hash=0xfc24d535 `placeholder.png` scene_referenced=true initially_visible=true
  - candidate qoi: eligible, encoded=491, decoded=57600, savings=57109 (99.1%), reason=selected

## Fonts

- resource_id 0xa1efebf0: `DejaVuSans.ttf` @16px
- resource_id 0x44a4e995: `DejaVuSans.ttf` @14px

## Binds

- GSP_BIND_ENCODED = 1
- GSP_BIND_SURFACE = 2

## Optimization notes

- dead objects removed: 0
- zero-area commands skipped: 0
- occlusion cull removed: 0
- background fills removed: 0
- same-color rects merged: 0
- static bake: none
- animation players: 0
- animation frame bytes: 0
