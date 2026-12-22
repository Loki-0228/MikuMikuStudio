#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace llm_translator {

struct OdsRow {
    std::vector<std::string> cells;
};

struct OdsSheet {
    std::string name;
    std::vector<OdsRow> rows;
};

inline std::string XmlEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char ch : in) {
        // Strip XML 1.0 illegal control characters (preserve tab, LF, CR).
        if (ch < 0x20 && ch != 0x09 && ch != 0x0A && ch != 0x0D) continue;
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(static_cast<char>(ch)); break;
        }
    }
    return out;
}

inline uint32_t Crc32(const std::string& data) {
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

inline void AppendU16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
}

inline void AppendU32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    out.push_back(static_cast<char>((v >> 24) & 0xFF));
}

inline std::string BuildMetaXml() {
    return
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<office:document-meta "
        "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
        "xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" "
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
        "office:version=\"1.2\">\n"
        "<office:meta>"
        "<meta:generator>MikuMikuStudio llm_translator/1.0</meta:generator>"
        "</office:meta>\n"
        "</office:document-meta>\n";
}

inline std::string BuildStylesXml() {
    return
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<office:document-styles "
        "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
        "xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" "
        "xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" "
        "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
        "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "
        "office:version=\"1.2\">\n"
        "<office:styles>"
        "<style:default-style style:family=\"table-cell\">"
        "<style:paragraph-properties style:tab-stop-distance=\"1.25cm\"/>"
        "<style:text-properties style:font-name=\"Calibri\" fo:font-size=\"10pt\"/>"
        "</style:default-style>"
        "<style:style style:name=\"Default\" style:family=\"table-cell\"/>"
        "</office:styles>\n"
        "<office:automatic-styles/>"
        "<office:master-styles/>"
        "</office:document-styles>\n";
}

inline std::string BuildSettingsXml() {
    return
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<office:document-settings "
        "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
        "xmlns:config=\"urn:oasis:names:tc:opendocument:xmlns:config:1.0\" "
        "office:version=\"1.2\">\n"
        "<office:settings/>"
        "</office:document-settings>\n";
}

inline std::string BuildContentXml(const std::vector<OdsSheet>& sheets) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<office:document-content "
        "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
        "xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" "
        "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "
        "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
        "xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\" "
        "xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\" "
        "xmlns:of=\"urn:oasis:names:tc:opendocument:xmlns:of:1.2\" "
        "office:version=\"1.2\">\n"
        "<office:automatic-styles>\n"
        "<style:style style:name=\"co1\" style:family=\"table-column\">"
        "<style:table-column-properties fo:break-before=\"auto\" style:column-width=\"4.5cm\"/>"
        "</style:style>\n"
        "<style:style style:name=\"ro1\" style:family=\"table-row\">"
        "<style:table-row-properties style:row-height=\"0.55cm\" fo:break-before=\"auto\"/>"
        "</style:style>\n"
        "<style:style style:name=\"ceHeader\" style:family=\"table-cell\" style:parent-style-name=\"Default\">"
        "<style:text-properties fo:font-weight=\"bold\"/>"
        "</style:style>\n"
        "</office:automatic-styles>\n"
        "<office:body><office:spreadsheet>\n";
    for (const auto& sheet : sheets) {
        size_t maxCols = 1;
        for (const auto& row : sheet.rows) {
            if (row.cells.size() > maxCols) maxCols = row.cells.size();
        }
        xml += "<table:table table:name=\"" + XmlEscape(sheet.name) + "\">\n";
        xml += "<table:table-column table:style-name=\"co1\" table:number-columns-repeated=\"" +
               std::to_string(maxCols) + "\" table:default-cell-style-name=\"Default\"/>\n";
        for (size_t r = 0; r < sheet.rows.size(); ++r) {
            const auto& row = sheet.rows[r];
            xml += "<table:table-row table:style-name=\"ro1\">";
            for (const auto& cell : row.cells) {
                const char* styleAttr = (r == 0) ? " table:style-name=\"ceHeader\"" : "";
                if (cell.empty()) {
                    xml += std::string("<table:table-cell") + styleAttr + "/>";
                } else {
                    xml += std::string("<table:table-cell") + styleAttr +
                           " office:value-type=\"string\" calcext:value-type=\"string\"><text:p>" +
                           XmlEscape(cell) +
                           "</text:p></table:table-cell>";
                }
            }
            xml += "</table:table-row>\n";
        }
        xml += "</table:table>\n";
    }
    xml += "</office:spreadsheet></office:body></office:document-content>\n";
    return xml;
}

// Writes a strict ODF 1.2 uncompressed OpenDocument Spreadsheet (.ods)
// accepted without repair prompts by Microsoft Excel and LibreOffice Calc.
inline bool WriteOdsFile(const wchar_t* path, const std::vector<OdsSheet>& sheets) {
    struct ZipEntry { std::string name; std::string data; };
    const std::string mime = "application/vnd.oasis.opendocument.spreadsheet";
    const std::string manifest =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.2\">\n"
        "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.2\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>\n"
        "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>\n"
        "<manifest:file-entry manifest:full-path=\"styles.xml\" manifest:media-type=\"text/xml\"/>\n"
        "<manifest:file-entry manifest:full-path=\"meta.xml\" manifest:media-type=\"text/xml\"/>\n"
        "<manifest:file-entry manifest:full-path=\"settings.xml\" manifest:media-type=\"text/xml\"/>\n"
        "</manifest:manifest>\n";
    // Per ODF 1.2 Packaging: "mimetype" MUST be the very first entry, stored uncompressed, with no extra field.
    const std::vector<ZipEntry> entries = {
        {"mimetype", mime},
        {"meta.xml", BuildMetaXml()},
        {"styles.xml", BuildStylesXml()},
        {"settings.xml", BuildSettingsXml()},
        {"content.xml", BuildContentXml(sheets)},
        {"META-INF/manifest.xml", manifest}
    };

    constexpr uint16_t kDosTime = 0x0000u; // 00:00:00
    constexpr uint16_t kDosDate = 0x5421u; // 2022-01-01 (non-zero valid DOS date for Excel)

    std::string zip;
    std::string central;
    for (const auto& e : entries) {
        const uint32_t offset = static_cast<uint32_t>(zip.size());
        const uint32_t crc = Crc32(e.data);
        const uint32_t sz = static_cast<uint32_t>(e.data.size());
        // Local file header
        AppendU32(zip, 0x04034B50u);
        AppendU16(zip, 20);       // version needed to extract (2.0)
        AppendU16(zip, 0x0800u);  // UTF-8 filename flag
        AppendU16(zip, 0);        // STORED (uncompressed)
        AppendU16(zip, kDosTime);
        AppendU16(zip, kDosDate);
        AppendU32(zip, crc);
        AppendU32(zip, sz);
        AppendU32(zip, sz);
        AppendU16(zip, static_cast<uint16_t>(e.name.size()));
        AppendU16(zip, 0);
        zip += e.name;
        zip += e.data;
        // Central directory header
        AppendU32(central, 0x02014B50u);
        AppendU16(central, 20);       // version made by
        AppendU16(central, 20);       // version needed
        AppendU16(central, 0x0800u);  // UTF-8 filename flag
        AppendU16(central, 0);        // STORED
        AppendU16(central, kDosTime);
        AppendU16(central, kDosDate);
        AppendU32(central, crc);
        AppendU32(central, sz);
        AppendU32(central, sz);
        AppendU16(central, static_cast<uint16_t>(e.name.size()));
        AppendU16(central, 0);
        AppendU16(central, 0);
        AppendU16(central, 0);
        AppendU16(central, 0);
        AppendU32(central, 0);
        AppendU32(central, offset);
        central += e.name;
    }
    const uint32_t cdOffset = static_cast<uint32_t>(zip.size());
    const uint32_t cdSize = static_cast<uint32_t>(central.size());
    zip += central;
    // End of central directory
    AppendU32(zip, 0x06054B50u);
    AppendU16(zip, 0);
    AppendU16(zip, 0);
    AppendU16(zip, static_cast<uint16_t>(entries.size()));
    AppendU16(zip, static_cast<uint16_t>(entries.size()));
    AppendU32(zip, cdSize);
    AppendU32(zip, cdOffset);
    AppendU16(zip, 0);

    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path, L"wb") != 0 || !fp) return false;
    const bool ok = std::fwrite(zip.data(), 1, zip.size(), fp) == zip.size();
    std::fclose(fp);
    return ok;
}

} // namespace llm_translator
