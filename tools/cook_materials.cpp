#include "jsd/compiled_texture.hpp"
#include "jsd/filesystem.hpp"

#include <iostream>
#include <string_view>

int main(int argc,char** argv) {
    try {
        const auto mode=argc==4?std::string_view(argv[3]):std::string_view{};
        if (argc!=3 && mode!="--compact" && mode!="--compact-facades")
            throw std::invalid_argument("Usage: jsd-cook-materials INPUT_DIRECTORY OUTPUT_DIRECTORY [--compact|--compact-facades]");
        const auto source=jsd::utf8_path(argv[1]),output=jsd::utf8_path(argv[2]);
        std::filesystem::create_directories(output);
        unsigned count=0;
        for (const auto& entry:std::filesystem::directory_iterator(source)) {
            if (!entry.is_regular_file() || entry.path().extension()!=".png") continue;
            auto path=output/entry.path().filename();
            path.replace_extension(".mip");
            const auto stem=entry.path().stem().u8string();
            const bool facade=stem.starts_with(u8"facade-hd-") || stem.starts_with(u8"facade-urban-") ||
                stem.starts_with(u8"facade-core-");
            const bool compact=mode=="--compact" || (mode=="--compact-facades" && facade);
            const auto storage=compact?jsd::MaterialAlbedoStorage::PreferBlocks:jsd::MaterialAlbedoStorage::Pixels;
            if (jsd::compileMaterialMipmaps(entry.path(),path,storage)) ++count;
        }
        std::cout<<count<<" compiled materials\n";
        return count?0:1;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
