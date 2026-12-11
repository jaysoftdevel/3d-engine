#include "jsd/compiled_texture.hpp"
#include "jsd/filesystem.hpp"

#include <iostream>

int main(int argc,char** argv) {
    try {
        if (argc!=3) throw std::invalid_argument("Usage: jsd-cook-materials INPUT_DIRECTORY OUTPUT_DIRECTORY");
        const auto source=jsd::utf8_path(argv[1]),output=jsd::utf8_path(argv[2]);
        std::filesystem::create_directories(output);
        unsigned count=0;
        for (const auto& entry:std::filesystem::directory_iterator(source)) {
            if (!entry.is_regular_file() || entry.path().extension()!=".png") continue;
            auto path=output/entry.path().filename();
            path.replace_extension(".mip");
            if (jsd::compileMaterialMipmaps(entry.path(),path)) ++count;
        }
        std::cout<<count<<" compiled materials\n";
        return count?0:1;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
