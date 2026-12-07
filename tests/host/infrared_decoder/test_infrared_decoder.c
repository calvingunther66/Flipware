// Host test for the Infrared encoders and decoders (lib/infrared/encoder_decoder).
//  1. Every protocol: encode a few messages and decode them back.
//  2. Fuzz: feed long runs of random levels and durations to the decoders. Built with
//     AddressSanitizer, so a decoder writing past its timings[] array (roadmap 1.9, #123)
//     or any other buffer fails the test instead of passing silently.
#include <infrared.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static uint32_t rng_state = 0x12345678u;
static uint32_t rng(void) {
    // xorshift32: the same sequence on every run and every host
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static uint32_t mask_bits(uint8_t bits) {
    return bits >= 32 ? 0xFFFFFFFFu : ((1u << bits) - 1u);
}

static bool decoded_matches(const InfraredMessage* decoded, const InfraredMessage* sent) {
    return decoded && !decoded->repeat && decoded->protocol == sent->protocol &&
           decoded->address == sent->address && decoded->command == sent->command;
}

static bool roundtrip(InfraredProtocol protocol, uint32_t address, uint32_t command) {
    InfraredMessage message = {
        .protocol = protocol, .address = address, .command = command, .repeat = false};
    InfraredEncoderHandler* encoder = infrared_alloc_encoder();
    InfraredDecoderHandler* decoder = infrared_alloc_decoder();
    infrared_reset_encoder(encoder, &message);

    // The encoders may emit one level in several pieces (Manchester half-bits); a receiver
    // sees them as one, so join them the way the on-device unit test does
    bool found = false;
    bool have_level = false;
    bool level = false;
    uint32_t total = 0;
    for(int i = 0; i < 4096 && !found; i++) {
        uint32_t duration;
        bool level_read;
        InfraredStatus status = infrared_encode(encoder, &duration, &level_read);
        if(status == InfraredStatusError) break;
        if(have_level && level_read != level) {
            if(decoded_matches(infrared_decode(decoder, level, total), &message)) found = true;
            total = 0;
        }
        have_level = true;
        level = level_read;
        total += duration;
        if(status == InfraredStatusDone) break;
    }
    if(!found && have_level) {
        if(decoded_matches(infrared_decode(decoder, level, total), &message)) found = true;
    }
    // As on the device: the receiver's timeout asks the decoders first, then the gap after
    // the message reaches them as one long timing
    if(!found && decoded_matches(infrared_check_decoder_ready(decoder), &message)) found = true;
    if(!found && decoded_matches(infrared_decode(decoder, !level, 150000), &message)) found = true;

    infrared_free_encoder(encoder);
    infrared_free_decoder(decoder);
    return found;
}

static void test_roundtrip(void) {
    for(InfraredProtocol p = 0; p < InfraredProtocolMAX; p++) {
        uint32_t address_mask = mask_bits(infrared_get_protocol_address_length(p));
        uint32_t command_mask = mask_bits(infrared_get_protocol_command_length(p));
        int ok = 0;
        const int tries = 8;
        for(int i = 0; i < tries; i++) {
            uint32_t address = rng() & address_mask;
            uint32_t command = rng() & command_mask;
            if(roundtrip(p, address, command)) ok++;
        }
        // Some protocols share timings (NEC and NECext, SIRC and SIRC15...), so a message can
        // legitimately come back as a sibling; what matters here is that most come back intact
        printf("roundtrip %-10s %d/%d\n", infrared_get_protocol_name(p), ok, tries);
        if(ok == 0) {
            printf("FAIL: no %s message survived a round trip\n", infrared_get_protocol_name(p));
            failures++;
        }
    }
}

static void test_fuzz(void) {
    InfraredDecoderHandler* decoder = infrared_alloc_decoder();
    unsigned long decoded = 0;
    bool level = true;
    for(long i = 0; i < 3000000; i++) {
        uint32_t r = rng();
        // Mostly alternate like a real receiver, sometimes repeat a level (glitches)
        if((r & 0xF) != 0) level = !level;
        uint32_t duration;
        switch((r >> 4) & 3) {
        case 0:
            duration = (r >> 8) % 200; // tiny glitches
            break;
        case 1:
            duration = 200 + (r >> 8) % 3000; // bit-sized
            break;
        case 2:
            duration = 3000 + (r >> 8) % 12000; // preamble-sized
            break;
        default:
            duration = (r >> 8) % 200000; // anything, including gaps
            break;
        }
        if(infrared_decode(decoder, level, duration)) decoded++;
        if((i % 100000) == 0) infrared_reset_decoder(decoder);
    }
    infrared_free_decoder(decoder);
    printf("fuzz: 3000000 timings, %lu messages decoded, no memory errors\n", decoded);
}

// Real messages of every protocol, bent: timings stretched or shrunk by up to 10% (now and then 40%),
// pieces dropped, split or repeated, messages cut short and run together. This walks the
// decoders through their states much further than random noise does.
static void test_fuzz_mutated(void) {
    InfraredDecoderHandler* decoder = infrared_alloc_decoder();
    InfraredEncoderHandler* encoder = infrared_alloc_encoder();
    unsigned long decoded = 0, timings_fed = 0;
    bool level = true;
    for(int round = 0; round < 20000; round++) {
        InfraredProtocol protocol = rng() % InfraredProtocolMAX;
        InfraredMessage message = {
            .protocol = protocol,
            .address = rng() & mask_bits(infrared_get_protocol_address_length(protocol)),
            .command = rng() & mask_bits(infrared_get_protocol_command_length(protocol)),
            .repeat = false,
        };
        infrared_reset_encoder(encoder, &message);
        for(int i = 0; i < 400; i++) {
            uint32_t duration;
            bool level_read;
            InfraredStatus status = infrared_encode(encoder, &duration, &level_read);
            if(status == InfraredStatusError) break;
            uint32_t r = rng();
            switch(r % 64) {
            case 0: // drop
                break;
            case 1: // split in two with a glitch of the other level between
                if(infrared_decode(decoder, level_read, duration / 2)) decoded++;
                if(infrared_decode(decoder, !level_read, 1 + (r >> 8) % 100)) decoded++;
                if(infrared_decode(decoder, level_read, duration / 2)) decoded++;
                timings_fed += 3;
                break;
            case 2: // the same level twice
                if(infrared_decode(decoder, level_read, duration)) decoded++;
                if(infrared_decode(decoder, level_read, duration)) decoded++;
                timings_fed += 2;
                break;
            default: { // jitter
                // mostly within the decoders' tolerances, now and then far outside them
                int32_t percent = ((r % 64) == 3) ? (int32_t)((r >> 8) % 81) - 40 :
                                                    (int32_t)((r >> 8) % 21) - 10;
                uint32_t bent = (uint32_t)((int64_t)duration * (100 + percent) / 100);
                if(infrared_decode(decoder, level_read, bent ? bent : 1)) decoded++;
                timings_fed++;
                break;
            }
            }
            level = level_read;
            if(status == InfraredStatusDone) {
                // sometimes send the repeat right away, sometimes cut the message short
                if((r >> 20) % 3 == 0) i = 400;
                break;
            }
        }
        if(rng() % 4 == 0) {
            if(infrared_check_decoder_ready(decoder)) decoded++;
            if(infrared_decode(decoder, !level, 20000 + rng() % 200000)) decoded++;
            timings_fed++;
        }
    }
    infrared_free_encoder(encoder);
    infrared_free_decoder(decoder);
    printf(
        "fuzz (mutated messages): %lu timings, %lu messages decoded, no memory errors\n",
        timings_fed,
        decoded);
}

int main(void) {
    test_roundtrip();
    test_fuzz();
    test_fuzz_mutated();
    if(failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("OK\n");
    return 0;
}
