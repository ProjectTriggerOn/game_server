#include <cstdint>

#include "../test_util.h"
#include "../../tools/lab_port.h"

TEST(lab_port_accepts_range_endpoints) {
    std::uint16_t port = 0;
    CHECK(ParseLabPort("7900", port));
    CHECK_EQ(port, 7900);
    CHECK(ParseLabPort("7999", port));
    CHECK_EQ(port, 7999);
}

TEST(lab_port_rejects_out_of_range_and_malformed) {
    const char* rejected[] = {"7899",  "8000",  "7777", "73313", "",
                              "79a0",  "+7901", " 7901", "-7901", "07901",
                              "99999999999999999999"};
    std::uint16_t port = 0;
    for (const char* text : rejected) {
        CHECK(!ParseLabPort(text, port));
    }
}
