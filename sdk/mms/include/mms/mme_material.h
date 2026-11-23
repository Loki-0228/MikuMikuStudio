#ifndef MMS_MME_MATERIAL_H
#define MMS_MME_MATERIAL_H

#include <stdint.h>

/* Per-draw values of the legacy bool parameters in the stock MME binder. */
#define MMS_MME_USE_TEXTURE 1u
#define MMS_MME_USE_SPHERE_MAP 2u
#define MMS_MME_USE_TOON 4u
#define MMS_MME_USE_SUBTEXTURE 8u
#define MMS_MME_SPHERE_MAP_ADD 16u
#define MMS_MME_ADDITIVE 32u
#define MMS_MME_CHARACTER_TRANSPARENT 64u
#define MMS_MME_SHADOW_PARTIAL 128u

#define MMS_MME_TEXTURE_ADD 0u
#define MMS_MME_TEXTURE_MULTIPLY 1u
#define MMS_MME_SPHERE_TEXTURE_ADD 2u
#define MMS_MME_SPHERE_TEXTURE_MULTIPLY 3u

typedef struct MmsMmeDrawCountsV1 {
    int32_t vertexCount, subsetCount; /* Whole object, including subsets with no draw. */
} MmsMmeDrawCountsV1;

/* Values of the legacy, unannotated MME effect parameters. This is separate
   from the EDGECOLOR, SPECULAR and DIFFUSE semantics. */
typedef struct MmsMmeMaterialColorsV1 {
    float egColor[4];
    float spcColor[4];
    float difColor[4];
} MmsMmeMaterialColorsV1;

#endif
