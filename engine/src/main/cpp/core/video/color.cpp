#include "core/video/color.h"

#include "core/ndi/xml_scan.h"

namespace lp {

std::optional<ColorDescription> parseColorInfo(std::string_view metadataXml) {
    // Cheap rejection: this runs on per-frame metadata.
    if (metadataXml.find("ndi_color_info") == std::string_view::npos) return std::nullopt;
    const auto element = findXmlElement(metadataXml, "ndi_color_info");
    if (!element) return std::nullopt;

    const std::string transfer = element->get("transfer");
    const std::string matrix = element->get("matrix");
    const std::string primaries = element->get("primaries");

    ColorDescription color;
    if (transfer == "bt_2100_pq") color.transfer = Transfer::Pq;
    if (transfer == "bt_2100_hlg") color.transfer = Transfer::Hlg;

    const bool wide = color.isHdr() || transfer == "bt_2020";
    if (matrix == "bt_601") color.matrix = Matrix::Bt601;
    else if (matrix == "bt_709") color.matrix = Matrix::Bt709;
    else if (matrix == "bt_2020" || matrix == "bt_2100") color.matrix = Matrix::Bt2020;
    else color.matrix = wide ? Matrix::Bt2020 : Matrix::Bt709;

    // BT.601 primaries differ from BT.709 by less than most displays' calibration error; treat them alike.
    if (primaries == "bt_601" || primaries == "bt_709") color.primaries = Primaries::Bt709;
    else if (primaries == "bt_2020" || primaries == "bt_2100") color.primaries = Primaries::Bt2020;
    else color.primaries = (wide || color.matrix == Matrix::Bt2020) ? Primaries::Bt2020 : Primaries::Bt709;
    return color;
}

const char* toString(Matrix matrix) {
    switch (matrix) {
        case Matrix::Bt601: return "BT.601";
        case Matrix::Bt709: return "BT.709";
        case Matrix::Bt2020: return "BT.2020";
    }
    return "?";
}

const char* toString(Transfer transfer) {
    switch (transfer) {
        case Transfer::Sdr: return "SDR";
        case Transfer::Pq: return "PQ";
        case Transfer::Hlg: return "HLG";
    }
    return "?";
}

const char* toString(Primaries primaries) {
    switch (primaries) {
        case Primaries::Bt709: return "BT.709";
        case Primaries::Bt2020: return "BT.2020";
    }
    return "?";
}

}  // namespace lp
