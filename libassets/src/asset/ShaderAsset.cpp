//
// Created by droc101 on 7/23/25.
//

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glslang/Public/ShaderLang.h>
#include <iterator>
#include <libassets/asset/Asset.h>
#include <libassets/asset/ShaderAsset.h>
#include <libassets/util/AssetContainer.h>
#include <libassets/util/DataWriter.h>
#include <libassets/util/Error.h>
#include <libassets/util/FileIo.h>
#include <libassets/util/ShaderCompiler.h>
#include <vector>

ShaderAsset::ShaderAsset()
{
    Reset();
}

Asset::AssetType ShaderAsset::GetAssetType() const
{
    return AssetType::ASSET_TYPE_SHADER;
}

uint8_t ShaderAsset::GetAssetTypeVersion() const
{
    return SHADER_ASSET_VERSION;
}

void ShaderAsset::Reset()
{
    type = ShaderType::SHADER_TYPE_FRAGMENT;
    glsl = "";
}

Error ShaderAsset::SaveToBuffer(DataWriter &writer) const
{
    SaveToBufferEx(writer);
    return Errors::OK;
}

void ShaderAsset::SaveToBufferEx(DataWriter &writer) const
{
    writer.Write<uint8_t>(static_cast<uint8_t>(type));
    writer.WriteString(glsl);
}

Error ShaderAsset::Import(const std::string &filePath)
{
    Reset();
    return FileIo::ReadFileToString(filePath, glsl);
}

Error ShaderAsset::SaveToAssetEx(const std::string &filePath) const
{
    DataWriter writer{};
    SaveToBufferEx(writer);
    std::vector<uint8_t> data{};
    writer.CopyToVector(data);

    return AssetContainer::SaveToFile(filePath,
                                      data,
                                      GetAssetType(),
                                      GetAssetTypeVersion(),
                                      AssetContainer::BEST_COMPRESSION);
}
