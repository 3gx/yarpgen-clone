#include <iostream>
#include <string_view>

namespace {
void print_help(std::ostream &out) {
    out << "Usage: yarpgen [--help] [--version]\n"
           "Clean-room YARPGen reimplementation (generator under construction).\n";
}
} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::cout << "yarpgen-reimpl 0.1.0\n";
        return 0;
    }
    if (argc == 1 || (argc == 2 && std::string_view(argv[1]) == "--help")) {
        print_help(std::cout);
        return 0;
    }
    std::cerr << "error: unsupported arguments\n";
    print_help(std::cerr);
    return 2;
}
