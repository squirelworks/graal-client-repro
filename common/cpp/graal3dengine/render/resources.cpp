#include "resources.hpp"

#include "read_3ds.hpp"
#include "read_dif.hpp"
#include "read_ft.hpp"
#include "read_dts.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace graal3d::render {

std::string lowerName(const std::string& name) {
  // The base name only: a server names files without folders, and a
  // shape may name its texture with one.
  std::string base = name;
  const size_t slash = base.find_last_of("/\\");
  if (slash != std::string::npos) base = base.substr(slash + 1);
  for (char& c : base) c = char(std::tolower(static_cast<unsigned char>(c)));
  return base;
}

namespace {

std::string extensionOf(const std::string& lower) {
  const size_t dot = lower.find_last_of('.');
  return dot == std::string::npos ? std::string() : lower.substr(dot);
}

bool readAll(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  const std::streamoff size = f.tellg();
  if (size < 0 || size > (64 << 20)) return false;  // rebuild policy: 64 MiB
  f.seekg(0);
  out.resize(size_t(size));
  return size == 0 || bool(f.read(reinterpret_cast<char*>(out.data()), size));
}

enum class ImageKind { kPng8, kPng16, kJpeg, kGif, kOther };

ImageKind sniff(const std::vector<uint8_t>& b) {
  static const uint8_t png[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (b.size() >= 25 && std::equal(png, png + 8, b.begin())) return b[24] > 8 ? ImageKind::kPng16 : ImageKind::kPng8;
  if (b.size() >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return ImageKind::kJpeg;
  if (b.size() >= 6 && b[0] == 'G' && b[1] == 'I' && b[2] == 'F' && b[3] == '8') return ImageKind::kGif;
  return ImageKind::kOther;
}

const char* const kImageExtensions[] = {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga"};

}  // namespace

void Resources::addRoot(const std::string& dir) {
  roots_.push_back(dir);
  rescan();
}

void Resources::rescan() {
  index_.clear();
  for (const std::string& root : roots_) {
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
      if (!it->is_regular_file(ec)) continue;
      const std::string key = lowerName(it->path().filename().string());
      index_.emplace(key, it->path().string());  // the first root wins
    }
  }
  // Forget misses so new files load; keep what loaded.
  for (auto it = shapes_.begin(); it != shapes_.end();) it = it->second ? std::next(it) : shapes_.erase(it);
  for (auto it = textures_.begin(); it != textures_.end();) it = it->second ? std::next(it) : textures_.erase(it);
  logged_.clear();
  missing_.clear();
}

std::string Resources::find(const std::string& name) const {
  auto it = index_.find(lowerName(name));
  return it == index_.end() ? std::string() : it->second;
}

void Resources::note(const std::string& what) {
  if (log_ && logged_.insert(what).second) log_(what);
}

const Shape* Resources::shape(const std::string& name, bool named) {
  const std::string key = lowerName(name);
  if (named) shapesNamed_.insert(key);
  auto it = shapes_.find(key);
  if (it != shapes_.end()) return it->second.get();
  std::unique_ptr<Shape> loaded;
  const std::string path = find(key);
  const std::string ext = extensionOf(key);
  if (path.empty()) {
    note("Graal3D: shape " + name + " is not here");
    if (named) missing_.insert(key);
  } else if (ext != ".3ds" && ext != ".dts" && ext != ".dif" && ext != ".ft") {
    note("Graal3D: cannot draw " + ext + " shapes yet (" + name + ")");
  } else {
    std::vector<uint8_t> bytes;
    auto s = std::make_unique<Shape>();
    std::string error;
    if (!readAll(path, bytes)) {
      note("Graal3D: cannot read " + path);
    } else if (!(ext == ".dts"   ? readDts(bytes, *s, error)
                 : ext == ".dif" ? readDif(bytes, *s, error)
                 : ext == ".ft"  ? readFt(bytes, *s, error)
                                 : read3ds(bytes, *s, error))) {
      note("Graal3D: " + name + ": " + error);
    } else {
      s->kind = ext == ".dts" ? Shape::kDts : ext == ".dif" ? Shape::kDif : ext == ".ft" ? Shape::kFt : Shape::k3ds;
      loaded = std::move(s);
    }
  }
  const Shape* result = loaded.get();
  shapes_[key] = std::move(loaded);
  return result;
}

std::string Resources::lookupTexturePath(const std::string& name) const {
  const std::string key = lowerName(name);
  std::string path = find(key);
  if (!path.empty()) return path;
  const std::string ext = extensionOf(key);
  const bool imageExt = std::find(std::begin(kImageExtensions), std::end(kImageExtensions), ext) !=
                        std::end(kImageExtensions);
  const auto withImageExtension = [&](const std::string& stem) {
    for (const char* suffix : kImageExtensions) {
      const std::string candidate = find(stem + suffix);
      if (!candidate.empty()) return candidate;
    }
    return std::string{};
  };
  // A dotted material stem (base.marble) gets its image suffix appended.
  if (!imageExt) {
    path = withImageExtension(key);
    if (!path.empty() || ext.empty()) return path;
  }
  const std::string stem = key.substr(0, key.size() - ext.size());
  // 5.x also stores textures without their image extension.
  path = find(stem);
  if (!path.empty()) return path;
  path = withImageExtension(stem);
  if (!path.empty()) return path;
  return imageExt ? withImageExtension(key) : std::string{};
}

const Texture* Resources::texture(const std::string& name, bool named) {
  if (name.empty()) return nullptr;
  const std::string key = lowerName(name);
  auto it = textures_.find(key);
  if (it != textures_.end()) return it->second.get();
  std::unique_ptr<Texture> loaded;
  const std::string path = lookupTexturePath(key);
  if (path.empty()) {
    note("Graal3D: texture " + name + " is not here");
    // A later named lookup must still be able to request an absent texture.
    if (!named) return nullptr;
    missing_.insert(key);
  } else {
    std::vector<uint8_t> bytes;
    auto t = std::make_unique<Texture>();
    std::string error;
    ImageKind kind = ImageKind::kOther;
    if (!readAll(path, bytes)) {
      note("Graal3D: cannot read texture " + path);
    } else if (formats_ == ImageFormats::kClient512 &&
               ((kind = sniff(bytes)) == ImageKind::kPng16 || kind == ImageKind::kOther)) {
      note("Graal3D: the client does not draw this kind of image (" + path + ")");
    } else if (!decodeImage(bytes.data(), bytes.size(), *t, error)) {
      note("Graal3D: cannot read texture " + path + (error.empty() ? "" : ": " + error));
    } else if (formats_ == ImageFormats::kClient512 && (t->width > kClientMaxTextureSide || t->height > kClientMaxTextureSide)) {
      // The real 5.12 draws 1024 a side but not 2048 or 4096 (lab, GDI):
      // the shape draws untextured white.
      note("Graal3D: the client does not draw a texture this large (" + path + ")");
    } else {
      if (formats_ == ImageFormats::kClient512 && kind == ImageKind::kGif)
        for (uint32_t& p : t->pixels)
          if (alpha(p) < 128) p = packRgba(255, 255, 255);
      loaded = std::move(t);
    }
  }
  const Texture* result = loaded.get();
  textures_[key] = std::move(loaded);
  return result;
}

void Resources::forget(const std::string& name) {
  const std::string key = lowerName(name);
  shapes_.erase(key);
  textures_.erase(key);
  // A texture stored without its extension is looked up with one.
  std::string stem = key;
  const std::string ext = extensionOf(key);
  if (!ext.empty()) stem = key.substr(0, key.size() - ext.size());
  for (auto it = textures_.begin(); it != textures_.end();) {
    const std::string& k = it->first;
    const bool same = k == stem || k.compare(0, stem.size() + 1, stem + ".") == 0;
    it = same ? textures_.erase(it) : std::next(it);
  }
}

void Resources::putShape(const std::string& name, Shape shape) {
  shapes_[lowerName(name)] = std::make_unique<Shape>(std::move(shape));
}

void Resources::putTexture(const std::string& name, Texture texture) {
  textures_[lowerName(name)] = std::make_unique<Texture>(std::move(texture));
}

}  // namespace graal3d::render
