#include <cmr/cmr.hpp>
#include <iostream>

int main(int argc, char** argv) try {
    cmr::Client nasa;
    const std::string phrase = argc > 1 ? argv[1] : "ocean temperature";
    auto datasets = nasa.collections().keyword(phrase).limit(5).searchAsync();

    std::cout << "Collections matching " << phrase << '\n';
    for (const auto& dataset : datasets.get()) {
        std::cout << dataset.id() << "  " << dataset.shortName << ' ' << dataset.version
                  << "\n  " << dataset.title << '\n';
    }
} catch (const cmr::Error& e) {
    std::cerr << "Search failed: " << e.what() << '\n';
    return 1;
}
