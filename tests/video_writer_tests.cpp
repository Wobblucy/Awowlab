#include <catch2/catch_test_macros.hpp>

#include "Core/Video/VideoWriter.h"

#include <chrono>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct Folder {
    fs::path path = fs::temp_directory_path() / ("awl_video_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

std::string bytesOf(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void addAll(VideoWriter& writer, int pictures, uint32_t width, uint32_t height) {
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 255);
    for (int i = 0; i < pictures; ++i) {
        for (size_t p = 0; p < pixels.size(); p += 4) pixels[p] = static_cast<uint8_t>(p / 4 % width + i);
        while (!writer.ready()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        writer.add(pixels.data(), VideoWriter::Order::Rgba);
    }
}

// Seconds the film's own header gives, from its "mvhd"
double lengthOf(const std::string& film) {
    const size_t at = film.find("mvhd");
    if (at == std::string::npos) return 0;
    const auto number = [&](size_t from, int bytes) {
        uint64_t value = 0;
        for (int i = 0; i < bytes; ++i) value = value << 8 | static_cast<uint8_t>(film[from + i]);
        return static_cast<double>(value);
    };
    const bool wide = film[at + 4] == 1;
    return wide ? number(at + 28, 8) / number(at + 24, 4) : number(at + 20, 4) / number(at + 16, 4);
}

}  // namespace

TEST_CASE("A film is written as an MP4 of the right length", "[video]") {
    const Folder folder;
    const fs::path file = folder.path / L"pl\u00e4n.mp4";
    VideoWriter writer({file, 640, 360, 30, 1'000'000});
    addAll(writer, 45, 640, 360);
    writer.finish();
    while (!writer.done()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (writer.problem() == VideoWriter::Problem::NoEncoder) SKIP("This Windows has no H.264 encoder");
    REQUIRE(writer.problem() == VideoWriter::Problem::None);
    const std::string film = bytesOf(file);
    CHECK(film.substr(4, 4) == "ftyp");
    CHECK(film.find("avc1") != std::string::npos);
    CHECK(std::abs(lengthOf(film) - 1.5) < 0.05);
    CHECK(std::distance(fs::directory_iterator(folder.path), fs::directory_iterator()) == 1);
}

TEST_CASE("A film that is given up leaves what was there", "[video]") {
    const Folder folder;
    const fs::path file = folder.path / "plan.mp4";
    std::ofstream(file) << "the last one";
    {
        VideoWriter writer({file, 640, 360, 30, 1'000'000});
        addAll(writer, 10, 640, 360);
    }
    CHECK(bytesOf(file) == "the last one");
    CHECK(std::distance(fs::directory_iterator(folder.path), fs::directory_iterator()) == 1);
}

TEST_CASE("A film that can't be written says so", "[video]") {
    const Folder folder;
    VideoWriter writer({folder.path / "not there" / "plan.mp4", 640, 360, 30, 1'000'000});
    addAll(writer, 8, 640, 360);
    writer.finish();
    while (!writer.done()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(writer.problem() != VideoWriter::Problem::None);
}

TEST_CASE("A film for a size limit gets what is left for each second", "[video]") {
    CHECK(VideoWriter::bitsFor(10'000'000, 30, 8'000'000) == 2'400'000);
    CHECK(VideoWriter::bitsFor(10'000'000, 5, 8'000'000) == 8'000'000);
}
