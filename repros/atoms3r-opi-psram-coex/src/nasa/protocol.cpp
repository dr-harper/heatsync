// NASA-only dispatch. Upstream's `protocol.cpp` chose between NASA and
// Non-NASA by signature; this project is NASA-only so the branches and
// `looks_like_non_nasa_frame` heuristic are removed. The `extern` globals
// declared in `protocol.h` keep stub definitions here so existing callers
// (and any future re-vendoring of upstream) link cleanly.

#include "protocol.h"
#include <algorithm>
#include "compat.h"
#include "util.h"
#include "protocol_nasa.h"

namespace esphome
{
    namespace samsung_ac
    {
        // Kept as stub bindings — non-NASA-specific knobs no longer drive any
        // behaviour in this build, but the externs in protocol.h require a definition.
        bool non_nasa_keepalive = false;
        uint16_t non_nasa_tx_delay_ms = 0;

        ProtocolProcessing protocol_processing = ProtocolProcessing::NASA;

        uint16_t skip_data(std::vector<uint8_t> &data, int from)
        {
            return std::find(data.begin() + from, data.end(),
                             static_cast<unsigned char>(0x32))
                   - data.begin();
        }

        // Decode pipeline: feed bytes one by one; whenever we have enough to
        // form a NASA frame, hand it to `process_nasa_packet`.
        DecodeResult process_data(std::vector<uint8_t> &data, MessageTarget *target)
        {
            if (data.empty())
                return {DecodeResultType::Fill, 0};

            if (*data.begin() != 0x32)
                return {DecodeResultType::Discard, skip_data(data, 0)};

            DecodeResult result = try_decode_nasa_packet(data);
            if (result.type == DecodeResultType::Processed)
            {
                process_nasa_packet(target);
                return result;
            }
            if (result.type == DecodeResultType::Discard)
                return {DecodeResultType::Discard, skip_data(data, 1)};

            return result;
        }

        bool is_nasa_address(const std::string &address)
        {
            return address.size() != 2;
        }

        AddressType get_address_type(const std::string &address)
        {
            if (address == "c8" || address.rfind("10.", 0) == 0)
                return AddressType::Outdoor;

            if (address == "00" || address == "01" || address == "02" ||
                address == "03" || address.rfind("20.", 0) == 0)
                return AddressType::Indoor;

            return AddressType::Other;
        }

        Protocol *nasaProtocol = new NasaProtocol();

        Protocol *get_protocol(const std::string & /*address*/)
        {
            // NASA-only: ignore the address discriminator from upstream.
            return nasaProtocol;
        }
    } // namespace samsung_ac
} // namespace esphome
