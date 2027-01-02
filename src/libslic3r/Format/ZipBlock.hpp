#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <miniz.h>

namespace Slic3r {

// CRC-32 of two joined texts from the CRC-32 of each one.
inline uint32_t crc32_join(uint32_t first, uint32_t second, uint64_t second_size)
{
    // Polynomials modulo the CRC polynomial, highest power in the lowest bit.
    const auto multiply = [](uint32_t a, uint32_t b) {
        uint32_t product = 0;
        for (uint32_t bit = uint32_t(1) << 31; bit != 0; bit >>= 1) {
            if (a & bit) product ^= b;
            b = b & 1 ? (b >> 1) ^ 0xEDB88320u : b >> 1;
        }
        return product;
    };
    // Following the first text by second_size bytes multiplies its remainder by x^(8 * second_size).
    uint32_t shift = uint32_t(1) << 31, square = uint32_t(1) << 23;
    for (; second_size != 0; second_size >>= 1) {
        if (second_size & 1) shift = multiply(square, shift);
        square = multiply(square, square);
    }
    return multiply(shift, first) ^ second;
}

// A part of one ZIP member, compressed independently of the other parts, so that several cores can work on a member.
// Deflate data may be joined where the first part ends on a byte border and the second refers to nothing before it.
// Every ZIP program reads the result. It is slightly larger, as a part cannot refer to the text of the previous one.
class ZipBlock
{
public:
    // Scratch memory held by one object besides the compressed data.
    static constexpr size_t scratch_size = sizeof(tdefl_compressor);

    bool compress(const char *data, size_t size)
    {
        if (!m_compressor) m_compressor = std::make_unique<tdefl_compressor>();
        m_deflated.clear();
        m_size = size;
        m_crc  = uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char *>(data), size));
        const auto append = [](const void *data, int size, void *out) -> mz_bool {
            static_cast<std::string *>(out)->append(static_cast<const char *>(data), size_t(size));
            return MZ_TRUE;
        };
        // The same compression settings as mz_zip_writer_add_staged_open() with MZ_DEFAULT_COMPRESSION.
        const mz_uint flags = tdefl_create_comp_flags_from_zip_params(MZ_DEFAULT_LEVEL, -15, MZ_DEFAULT_STRATEGY);
        return tdefl_init(m_compressor.get(), append, &m_deflated, flags) == TDEFL_STATUS_OKAY &&
               tdefl_compress_buffer(m_compressor.get(), data, size, TDEFL_FULL_FLUSH) == TDEFL_STATUS_OKAY;
    }

    // Appends the part to an open member. As with mz_zip_writer_add_staged_data(), the member is lost after a failure.
    bool append_to(mz_zip_writer_staged_context &member) const
    {
        if (member.pCompressor == nullptr) return false;
        mz_zip_writer_add_state &state = member.add_state;
        const auto fail = [&member](mz_zip_error error) {
            mz_zip_set_last_error(member.pZip, error);
            member.pZip->m_pFree(member.pZip->m_pAlloc_opaque, member.pCompressor);
            member.pCompressor = nullptr;
            return false;
        };
        if (member.file_ofs + m_size > member.max_size) return fail(MZ_ZIP_FILE_READ_FAILED);
        // End the data given to the member's own compressor on a byte border. Later data will not refer to it.
        if (tdefl_compress_buffer(member.pCompressor, "", 0, TDEFL_FULL_FLUSH) != TDEFL_STATUS_OKAY) return fail(MZ_ZIP_COMPRESSION_FAILED);
        if (state.m_pZip->m_pWrite(state.m_pZip->m_pIO_opaque, state.m_cur_archive_file_ofs, m_deflated.data(), m_deflated.size()) != m_deflated.size())
            return fail(MZ_ZIP_FILE_WRITE_FAILED);
        state.m_cur_archive_file_ofs += m_deflated.size();
        state.m_comp_size += m_deflated.size();
        member.uncomp_crc32 = crc32_join(member.uncomp_crc32, m_crc, m_size);
        member.file_ofs += m_size;
        return true;
    }

private:
    std::unique_ptr<tdefl_compressor> m_compressor;
    std::string                       m_deflated;
    size_t                            m_size{ 0 };
    uint32_t                          m_crc{ 0 };
};

} // namespace Slic3r
