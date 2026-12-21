# .blpack packs: manifest model and validation.
# Zip I/O (libzip), JSON (nlohmann/json) and signatures (libsodium) land in milestone 4.
add_library(beatloom_packages PackManifest.cpp)
add_library(beatloom::packages ALIAS beatloom_packages)
target_include_directories(beatloom_packages PUBLIC include)
