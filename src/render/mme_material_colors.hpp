#pragma once

#include <d3d9.h>
#include <mms/mme_material.h>

namespace mikumikustudio {

inline MmsMmeMaterialColorsV1 ComposeMmeFixedColors(const D3DMATERIAL9& material, const D3DLIGHT9& light,
                                                     bool accessory)
{
    const auto& ambient = accessory ? material.Ambient : material.Diffuse;
    return {{ambient.r * light.Ambient.r + material.Emissive.r,
             ambient.g * light.Ambient.g + material.Emissive.g,
             ambient.b * light.Ambient.b + material.Emissive.b, material.Diffuse.a},
            {material.Specular.r * light.Specular.r, material.Specular.g * light.Specular.g,
             material.Specular.b * light.Specular.b, material.Power == 0.f ? .1f : material.Power},
            {material.Diffuse.r * light.Diffuse.r, material.Diffuse.g * light.Diffuse.g,
             material.Diffuse.b * light.Diffuse.b, 1.f}};
}

} // namespace mikumikustudio
