// Subsonic source: which songs are fetched as they are and which converted, and how a downloaded file's
// kind is told from its first bytes (a server's suffix can be wrong, and an error can come back as 200).
// Offline: no server is contacted. Pass tests/data to also read the sample files there.
#include "../src/subsonic.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
}
std::string sniff(const std::vector<unsigned char>& b) { return fm::subsonic_sniff(b.data(), b.size()); }
std::vector<unsigned char> bytes(const char* s, size_t pad = 0)
{
    std::vector<unsigned char> v(s, s + std::strlen(s));
    v.resize(v.size() + pad, 0);
    return v;
}
std::vector<unsigned char> head_of(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    std::vector<unsigned char> v(64);
    f.read(reinterpret_cast<char*>(v.data()), (std::streamsize)v.size());
    v.resize((size_t)f.gcount());
    return v;
}
}

int main(int argc, char** argv)
{
    if (argc > 2 && std::string(argv[1]) == "--sniff") {   // print what each given file is taken for
        for (int i = 2; i < argc; ++i) {
            const std::string e = sniff(head_of(argv[i]));
            std::printf("%-8s %s\n", e.empty() ? "(none)" : e.c_str(), argv[i]);
        }
        return 0;
    }
    using fm::subsonic_extension_for;
    check(subsonic_extension_for("mp3", "audio/mpeg", 2) == ".mp3", "mp3 kept");
    check(subsonic_extension_for("FLAC", "audio/flac", 2) == ".flac", "flac kept, any case");
    check(subsonic_extension_for("ogg", "audio/ogg", 2) == ".ogg", "vorbis kept");
    check(subsonic_extension_for("ogg", "audio/ogg; codecs=opus", 2).empty(), "opus in ogg converted");
    check(subsonic_extension_for("opus", "audio/ogg", 2).empty(), "opus converted");
    check(subsonic_extension_for("m4a", "audio/mp4", 2) == ".m4a", "m4a kept");
    check(subsonic_extension_for("m4a", "audio/mp4", 6).empty(), "surround converted");
    check(subsonic_extension_for("wma", "audio/x-ms-wma", 0) == ".wma", "unknown channel count kept");
    check(subsonic_extension_for("ape", "audio/x-ape", 2).empty(), "ape converted");
    check(subsonic_extension_for("", "", 2).empty(), "no suffix converted");

    check(sniff(bytes("fLaC", 8)) == ".flac", "flac bytes");
    check(sniff(bytes("ID3\x04", 8)) == ".mp3", "id3 bytes");
    check(sniff({0xFF, 0xFB, 0x90, 0x00}) == ".mp3", "mp3 frame");
    check(sniff({0xFF, 0xF1, 0x50, 0x80}) == ".aac", "adts frame");
    std::vector<unsigned char> vorbis = bytes("OggS", 32), opus = bytes("OggS", 32);
    std::memcpy(vorbis.data() + 28, "\x01vorbis", 7);
    std::memcpy(opus.data() + 28, "OpusHead", 8);
    check(sniff(vorbis) == ".ogg", "ogg vorbis bytes");
    check(sniff(opus).empty(), "ogg opus bytes refused");
    std::vector<unsigned char> wav = bytes("RIFF....WAVE"), mp4 = bytes("....ftypM4A ");
    std::memset(wav.data() + 4, 0, 4);
    std::memset(mp4.data(), 0, 4);
    check(sniff(wav) == ".wav", "wav bytes");
    check(sniff(mp4) == ".m4a", "mp4 bytes");
    check(sniff({0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66}) == ".wma", "asf bytes");
    check(sniff(bytes("{\"subsonic-response\":{\"status\":\"failed\"}}")).empty(), "json error refused");
    check(sniff(bytes("<?xml version=\"1.0\"?>")).empty(), "xml error refused");
    check(sniff({}).empty(), "empty refused");

    // Source lines: what they play and the name Custom shows.
    using fm::subsonic_source_body;
    using fm::subsonic_source_name;
    check(subsonic_source_body("genre:Reggae") == "genre:Reggae", "genre body");
    check(subsonic_source_name("genre:Reggae") == "Reggae", "genre name");
    check(subsonic_source_name(" artist: Bob Marley ") == "Bob Marley Radio", "artist name");
    check(subsonic_source_body("Island Vibes = genre:Reggae") == "genre:Reggae", "named body");
    check(subsonic_source_name("Island Vibes = genre:Reggae") == "Island Vibes", "named name");
    check(subsonic_source_name("Faves = starred") == "Faves", "named starred");
    check(subsonic_source_body("Faves = starred") == "starred", "named starred body");
    check(subsonic_source_name("library") == "Subsonic Library", "library name");
    check(subsonic_source_name("frequent") == "Most Played", "frequent name");
    check(subsonic_source_body("Road Trip") == "Road Trip", "playlist body");
    check(subsonic_source_body("A = B") == "A = B", "playlist with = kept whole");
    check(subsonic_source_name("genre:") == "genre:", "empty genre is a playlist name");

    if (argc > 1) {
        const std::string d = argv[1];
        check(sniff(head_of(d + "/stereo-44k.m4a")) == ".m4a", "sample m4a");
        check(sniff(head_of(d + "/stereo-44k.wma")) == ".wma", "sample wma");
        check(sniff(head_of(d + "/mono-video-48k.mp4")) == ".m4a", "sample mp4");
    }
    if (failures) return 1;
    std::printf("PASS subsonic: formats kept or converted, downloads told apart by their bytes, error answers refused, source lines named\n");
    return 0;
}
