#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace lp {

enum class Matrix : uint8_t { Bt601 = 0, Bt709 = 1, Bt2020 = 2 };
enum class Transfer : uint8_t { Sdr = 0, Pq = 1, Hlg = 2 };
enum class Primaries : uint8_t { Bt709 = 0, Bt2020 = 1 };

/// How to interpret a frame's samples.
///
/// The defaults are Rec.709 at every resolution. NDI's documentation lists BT.601 for SD and BT.2020 for UHD,
/// but the runtime itself (measured with 6.3.2, see docs/ARCHITECTURE.md) converts to and from RGB with
/// Rec.709 coefficients whatever the size, so that is what sources without metadata actually contain.
struct ColorDescription {
    Matrix matrix = Matrix::Bt709;
    Transfer transfer = Transfer::Sdr;
    Primaries primaries = Primaries::Bt709;

    bool isHdr() const { return transfer != Transfer::Sdr; }
    bool operator==(const ColorDescription&) const = default;
};

/// Reads `<ndi_color_info primaries= transfer= matrix=/>`, which may be nested in `<ndi_metadata_group>`.
/// Attributes that are missing or unknown are filled in from the ones that are present. Returns nullopt when
/// the element is absent.
std::optional<ColorDescription> parseColorInfo(std::string_view metadataXml);

const char* toString(Matrix matrix);
const char* toString(Transfer transfer);
const char* toString(Primaries primaries);

}  // namespace lp
