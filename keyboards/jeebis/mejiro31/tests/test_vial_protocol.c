// SPDX-License-Identifier: GPL-3.0-or-later
// Run the pinned keyboard's adapter regressions and our real protocol handler.
#include "adapter_fixture.c"
int vial_unlocked;
int vial_unlock_in_progress;
static bool eeprom_valid = true;
bool via_eeprom_is_valid(void) { return eeprom_valid; }
static void request(uint8_t *packet, uint8_t op, uint8_t flags, uint8_t en, uint8_t jp) {
    memset(packet, 0, 32);
    packet[0] = 0xfa; packet[1] = 1; packet[2] = op;
    memcpy(packet + 4, "M31WEB01", 8);
    packet[12] = flags; packet[13] = en; packet[14] = jp;
    raw_hid_receive_kb(packet, 32);
}
static void rule_request(uint8_t *packet, uint8_t op) {
    memset(packet, 0, 32);
    packet[0] = 0xfa; packet[1] = 2; packet[2] = op;
    memcpy(packet + 4, "M31RUL01", 8);
}
static void rule_transfer(uint8_t *packet, const mejiro_rule *rule, uint8_t action) {
    rule_request(packet, 2); raw_hid_receive_kb(packet, 32); assert(packet[3] == 0);
    for (uint8_t i = 0; i < 9; ++i) {
        rule_request(packet, 3);
        packet[12] = i;
        memcpy(packet + 16, (const uint8_t *)rule + i * 16, 16);
        raw_hid_receive_kb(packet, 32);
        assert(packet[3] == 0);
    }
    rule_request(packet, 4); packet[12] = action;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0);
}
static void test_rule_protocol(void) {
    setup();
    uint8_t packet[32];
    rule_request(packet, 0); raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0 && packet[12] == 0 && packet[13] == MEJIRO_RULE_CAPACITY && packet[14] == 1);
    vial_unlocked = 0;
    rule_request(packet, 2); raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 1);
    vial_unlocked = 1;
    mejiro_rule rule = {.kind = 0, .key_len = 3, .value_len = 3};
    memcpy(rule.key, "KA-", 3);
    memcpy(rule.value, "き", 3);
    rule_transfer(packet, &rule, 0);
    rule_request(packet, 0); raw_hid_receive_kb(packet, 32);
    assert(packet[12] == 1);
    mejiro_rule actual = {0};
    for (uint8_t i = 0; i < 9; ++i) {
        rule_request(packet, 1); packet[12] = 0; packet[13] = i;
        raw_hid_receive_kb(packet, 32);
        assert(packet[3] == 0);
        memcpy((uint8_t *)&actual + i * 16, packet + 16, 16);
    }
    assert(!memcmp(&actual, &rule, sizeof(rule)));
    setup(); // Runtime is cleared, then restored from the committed EEPROM bank.
    assert(mejiro_qmk_rule_count() == 1);
    vial_unlocked = 1;
    rule_transfer(packet, &rule, 1);
    assert(mock_rules[0].hidden);
    setup();
    assert(mejiro_qmk_rule_count() == 1 && mock_rules[0].hidden);
    vial_unlocked = 1;
    rule_transfer(packet, &rule, 2);
    setup();
    assert(mejiro_qmk_rule_count() == 0);
    // Fill the 16 KiB bank through the actual transport, then reload it.
    for (uint8_t i = 0; i < MEJIRO_RULE_CAPACITY; ++i) {
        rule.key_len = 2;
        rule.key[0] = 'A' + i / 26;
        rule.key[1] = 'A' + i % 26;
        rule_transfer(packet, &rule, 0);
    }
    setup();
    assert(mejiro_qmk_rule_count() == MEJIRO_RULE_CAPACITY);
    for (uint8_t i = 0; i < MEJIRO_RULE_CAPACITY; ++i) {
        assert(mock_rules[i].key[0] == 'A' + i / 26);
        assert(mock_rules[i].key[1] == 'A' + i % 26);
    }
    mejiro_qmk_rule_clear_all();
    assert(mejiro_rules_save());
    puts("dictionary transport, lock, EEPROM restore, hide and clear OK");
}
static void write_immediate_sokuon(uint8_t *packet, uint8_t enabled) {
    request(packet, 0, 0, 0, 0);
    packet[2] = 4;
    packet[26] = 0;
    packet[27] = enabled;
    raw_hid_receive_kb(packet, 32);
}
static void test_stroke_delay(void) {
    setup();
    uint8_t packet[32];
    request(packet, 0, 0, 0, 0);
    packet[2] = 10;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0 && packet[26] == MEJIRO_MAX_STROKE_DELAY && packet[27] == 0);
    const uint32_t original = settings_word;
    const unsigned writes = settings_writes;
    vial_unlocked = 0;
    packet[2] = 9;
    packet[27] = 2;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 1 && settings_writes == writes);
    vial_unlocked = 1;
    packet[27] = MEJIRO_MAX_STROKE_DELAY + 1;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 2 && settings_writes == writes);
    packet[27] = 2;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0 && packet[27] == 2 && settings_writes == writes + 1);
    assert(settings_word == (original | (UINT32_C(2) << 19)));
    keyboard_post_init_user();
    assert(mock_stroke_delay == 2 && mock_release_symbols == 0);

    request(packet, 0, 0, 0, 0);
    packet[2] = 9;
    packet[27] = 2;
    packet[28] = 0x53;
    packet[29] = 15;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0 && packet[28] == 0x53 && packet[29] == 15);
    assert(settings_word == ((original | (UINT32_C(2) << 19)) ^ (UINT32_C(15) << 23)));
    keyboard_post_init_user();
    assert(mock_stroke_delay == 2 && mock_release_symbols == 15);

    request(packet, 0, 0, 0, 0);
    packet[2] = 9;
    packet[27] = 1;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0 && packet[29] == 15); // Old Studio sends only depth.
}

static void test_conversion_keys(void) {
    setup();
    uint8_t packet[32];
    request(packet, 10, 0, 0, 0);
    assert(packet[3] == 0 && packet[30] == 0x43 && packet[31] == 0);
    for (uint8_t enabled = 1;; enabled = 0) {
        packet[2] = 9;
        packet[31] = enabled;
        vial_unlocked = 1;
        raw_hid_receive_kb(packet, 32);
        assert(packet[3] == 0 && packet[31] == enabled);
        keyboard_post_init_user();
        assert(conversion_keys == enabled);
        assert(custom_action(KC_LNG2, true) && input.layout.language == MJI_ENGLISH);
        assert(custom_action(KC_LNG1, true) && input.layout.language == MJI_JAPANESE);
        assert(presses[enabled ? KC_INT5 : KC_LNG2] == 1);
        assert(presses[enabled ? KC_INT4 : KC_LNG1] == 1);
        all_up();
        if (!enabled) break;
        request(packet, 9, 0, 0, 0); // Legacy Studio updates only depth.
        assert(packet[3] == 0 && packet[31] == 1);
    }
}

static void test_immediate_sokuon(void) {
    setup();
    uint8_t packet[32];
    request(packet, 0, 0, 0, 0);
    assert(packet[3] == 0 && packet[26] == 1 && packet[27] == 0);
    assert(!immediate_sokuon && !mock_immediate_sokuon);
    const uint32_t original = settings_word;
    const unsigned writes = settings_writes;
    vial_unlocked = 0;
    write_immediate_sokuon(packet, 1);
    assert(packet[3] == 1 && packet[27] == 0);
    vial_unlocked = 1;
    write_immediate_sokuon(packet, 2);
    assert(packet[3] == 2 && packet[27] == 0);
    assert(!mock_immediate_sokuon && settings_word == original && settings_writes == writes);
    ready = false;
    write_immediate_sokuon(packet, 1);
    assert(packet[3] == 3 && packet[27] == 0);
    ready = true;
    write_immediate_sokuon(packet, 1);
    assert(packet[3] == 0 && packet[27] == 1 && mock_immediate_sokuon);
    assert(settings_word == (original | UINT32_C(0x4000)) && settings_writes == writes + 1);
    write_immediate_sokuon(packet, 1);
    assert(packet[3] == 0 && settings_writes == writes + 1);
    request(packet, 1, 5, 1, 16);
    assert(packet[3] == 0 && packet[27] == 1);
    keyboard_post_init_user();
    request(packet, 0, 0, 0, 0);
    assert(packet[27] == 1 && mock_immediate_sokuon && packet[12] == 5 && packet[13] == 1 && packet[14] == 16);
    vial_unlocked = 1;
    write_immediate_sokuon(packet, 0);
    assert(packet[3] == 0 && packet[27] == 0 && !mock_immediate_sokuon);
    keyboard_post_init_user();
    assert(!mock_immediate_sokuon && !(settings_word & UINT32_C(0x4000)));
    assert(web_en_layout == 1 && web_jp_layout == 16 && input.layout.jis_host);
}
static void write_auto_ime_switch(uint8_t *packet, uint8_t enabled) {
    request(packet, 0, 0, 0, 0);
    packet[2] = 5;
    packet[29] = enabled;
    raw_hid_receive_kb(packet, 32);
}
static void test_auto_ime_switch_protocol(void) {
    setup();
    uint8_t packet[32];
    request(packet, 0, 0, 0, 0);
    assert(packet[3] == 0 && packet[28] == 1 && packet[29] == 1);
    uint32_t original = settings_word;
    unsigned writes = settings_writes;
    vial_unlocked = 0;
    write_auto_ime_switch(packet, 0);
    assert(packet[3] == 1 && packet[29] == 1);
    vial_unlocked = 1;
    write_auto_ime_switch(packet, 2);
    assert(packet[3] == 2 && packet[29] == 1);
    assert(settings_word == original && settings_writes == writes);
    write_auto_ime_switch(packet, 0);
    assert(packet[3] == 0 && packet[29] == 0 && !auto_ime_switch);
    assert(settings_word == (original | UINT32_C(0x8000)) && settings_writes == writes + 1);
    write_auto_ime_switch(packet, 0);
    assert(packet[3] == 0 && settings_writes == writes + 1);
    write_immediate_sokuon(packet, 1);
    assert(packet[3] == 0 && packet[27] == 1 && packet[29] == 0);
    keyboard_post_init_user();
    request(packet, 0, 0, 0, 0);
    assert(packet[28] == 1 && packet[29] == 0 && packet[27] == 1);
    vial_unlocked = 1;
    write_auto_ime_switch(packet, 1);
    assert(packet[3] == 0 && packet[29] == 1 && auto_ime_switch);
    assert(settings_word == (original | UINT32_C(0x4000)));
}
static void write_output_options(uint8_t *packet, uint8_t options) {
    request(packet, 0, 0, 0, 0);
    packet[2] = 6;
    packet[31] = options;
    raw_hid_receive_kb(packet, 32);
}
static void test_output_options_protocol(void) {
    setup();
    uint8_t packet[32];
    const uint32_t prior = UINT32_C(0x4d32e00f);
    settings_word = prior;
    keyboard_post_init_user();
    request(packet, 0, 0, 0, 0);
    assert((settings_word & UINT32_C(0xffff)) == (prior & UINT32_C(0xffff)));
    assert(packet[30] == 1 && packet[31] == 0 && packet[27] == 1 && packet[29] == 0);
    const unsigned writes = settings_writes;
    vial_unlocked = 0;
    write_output_options(packet, 7);
    assert(packet[3] == 1 && packet[31] == 0 && !mock_output_options);
    vial_unlocked = 1;
    write_output_options(packet, 8);
    assert(packet[3] == 2 && settings_writes == writes);
    for (uint8_t options = 1; options <= 7; ++options) {
        write_output_options(packet, options);
        assert(packet[3] == 0 && packet[31] == options && mock_output_options == options);
    }
    keyboard_post_init_user();
    request(packet, 0, 0, 0, 0);
    assert(packet[27] == 1 && packet[29] == 0 && packet[31] == 7 && mock_output_options == 7);
    write_output_options(packet, 0);
    assert(packet[3] == 0 && !packet[31] && !mock_output_options);
}
static void test_web_protocol(void) {
    setup();
    uint8_t packet[32];
    vial_unlocked = 0;
    request(packet, 0, 0, 0, 0);
    assert(packet[3] == 0 && packet[12] == (2 | (MJI_DEFAULT_MEJIRO ? 4 : 0)) && packet[16] == 16 && packet[17] == WEB_LAYOUT_COUNT && packet[18] == 1);
    uint32_t saved = settings_word;
    request(packet, 2, 0, 0, 0);
    assert(packet[3] == 1 && settings_word == saved && packet[18] == 1);
    request(packet, 1, 7, 1, 16);
    assert(packet[3] == 1 && settings_word == saved);
    vial_unlocked = 1;
    request(packet, 2, 0, 0, 0);
    assert(packet[3] == 0 && packet[18] == 0 && !mejiro_first_up_chord_send);
    assert(settings_word & UINT32_C(0x2000));
    keyboard_post_init_user();
    assert(!mejiro_first_up_chord_send);
    request(packet, 2, 0, 0, 0);
    packet[18] = 1;
    raw_hid_receive_kb(packet, 32);
    assert(packet[3] == 0 && packet[18] == 1 && mejiro_first_up_chord_send);
    assert(!(settings_word & UINT32_C(0x2000)));
    saved = settings_word;
    request(packet, 1, 6, WEB_LAYOUT_COUNT, 0);
    assert(packet[3] == 2 && settings_word == saved);
    // Hold a real key while changing context: no stuck output may survive.
    event(0, 1, true); tick(200);
    request(packet, 1, 7, 1, 16);
    assert(packet[3] == 0 && packet[13] == 1 && packet[14] == 16);
    assert(input.layout.jis_host && input.layout.alt_enabled && mejiro_mode);
    assert(input.ignored & (UINT64_C(1) << 1));
    all_up(); event(201, 1, false);
    keyboard_post_init_user();
    assert(web_en_layout == 1 && web_jp_layout == 16);
    assert(input.layout.maps[0].entries == mji_layout_graphite);
    assert(input.layout.maps[1].entries == mji_layout_o24);
    // Test that a site-selected runtime map actually changes emitted keys.
    event(300, 1, true); tick(500);
    assert(native_keys[KC_B]); // Graphite maps Q -> B.
    event(501, 1, false); all_up();
    packet[0] = 0xfa; packet[1] = 2;
    raw_hid_receive_kb(packet, 32); assert(packet[0] == 0xff);
    setup(); request(packet, 0, 0, 0, 0); // Ready flag is checked before all writes.
    ready = false; request(packet, 1, 6, 0, 0); assert(packet[3] == 3);
    ready = true; request(packet, 0, 0, 0, 0);
    assert(packet[19] == 1 && input.timing.combo_ms == MJI_COMBO_MS);
    packet[2] = 3; packet[20] = 100; packet[21] = 0;
    packet[22] = 40; packet[23] = 0; packet[24] = 250; packet[25] = 0;
    vial_unlocked = 0; raw_hid_receive_kb(packet, 32); assert(packet[3] == 1);
    vial_unlocked = 1; packet[20] = 100; packet[22] = 40; packet[24] = 250; packet[25] = 0;
    raw_hid_receive_kb(packet, 32); assert(packet[3] == 0);
    assert(input.timing.combo_ms == 100 && input.timing.continuation_ms == 40 && input.timing.long_hold_ms == 250);
    assert(web_load_timing().combo_ms == 100 && web_load_timing().long_hold_ms == 250);
    packet[24] = 30; packet[25] = 0;
    raw_hid_receive_kb(packet, 32); assert(packet[3] == 2 && input.timing.long_hold_ms == 250);
    eeprom_valid = false; via_init_kb();
    assert(((settings_word >> 3) & 31) == MJI_WEB_EN_DEFAULT);
    assert(((settings_word >> 8) & 31) == MJI_WEB_JP_DEFAULT);
    puts("site protocol identity, lock, validation, context barrier, persisted layouts and real key output OK");
}
static void test_unlock_barrier(void) {
    setup();
    const uint16_t expected_q = KC_Q; // setup() intentionally selects QWERTY for input regressions.
    event(0, 1, true); tick(200); assert(native_keys[expected_q]);
    vial_unlock_in_progress = 1;
    tick(201); all_up();
    event(202, 0, true);
    event(203, 11, true);
    tick(500); all_up();
    event(501, 1, false);
    event(502, 0, false);
    assert(!(input.physical & 3));
    vial_unlock_in_progress = 0;
    tick(503); all_up();
    assert(input.ignored & (UINT64_C(1) << 11));
    event(504, 11, false); all_up();
    event(600, 1, true); tick(800);
    assert(native_keys[expected_q]);
    event(801, 1, false); all_up();
    puts("unlock barrier suppresses engine output, tracks releases and resumes input OK");
}
static void test_extra_combos(void) {
    const uint8_t pairs[][2] = {{0,12},{0,1},{12,13},{40,41},{22,23},{10,11},{28,40},{28,41},{30,42},{30,43}};
    for (unsigned i = 0; i < 10; ++i) {
        setup();
        dynamic_maps[i < 6 ? 12 : 14][0][i < 6 ? i : i - 6] = KC_ESC;
        event(0, pairs[i][0], true);
        event(10, pairs[i][1], true);
        tick(250);
        event(251, pairs[i][0], false);
        event(252, pairs[i][1], false);
        tick(500);
        assert(presses[KC_ESC] == 1);
        setup();
        dynamic_maps[i < 6 ? 13 : 15][0][i < 6 ? i : i - 6] = KC_LALT;
        event(0, pairs[i][0], true);
        event(10, pairs[i][1], true);
        tick(500);
        assert(native_mods & MOD_BIT(KC_LALT));
        event(501, pairs[i][0], false);
        event(502, pairs[i][1], false);
        tick(800);
        assert(!(native_mods & MOD_BIT(KC_LALT)));
    }
    setup();
    dynamic_maps[12][0][6] = KC_F1; // Shift Keyboard, combo index 0.
    assert(read_binding_code(1, 48) == KC_F1 && read_binding_code(0, 48) == KC_NO);
    dynamic_maps[13][2][5] = KC_RALT; // Function Hold, combo index 5.
    assert(read_binding_code(10, 53) == KC_RALT);
    dynamic_maps[12][2][6] = KC_ESC;
    mji_context_t steno = {.layers = {MJI_STENO}, .layer_count = 1};
    mji_binding_t inactive = lookup_callback(NULL, 48, &steno);
    assert(inactive.tap == KC_NO && inactive.hold_layer == MJI_NO_LAYER);
    setup();
    event(0, 0, true); event(10, 1, true); tick(250);
    event(251, 0, false); event(252, 1, false); tick(500);
    assert(presses[KC_GRV] == 1 && presses[KC_Q] == 1);
    puts("six extension combos support real Tap/Hold; empty combos preserve normal keys OK");
}
static void test_declarative_defaults(void) {
    setup();
    keyboard_post_init_user();
    assert(web_en_layout == MJI_WEB_EN_DEFAULT && web_jp_layout == MJI_WEB_JP_DEFAULT);
    assert(input.layout.maps[0].entries == web_layouts[MJI_WEB_EN_DEFAULT].entries);
    assert(input.layout.maps[1].entries == web_layouts[MJI_WEB_JP_DEFAULT].entries);
    puts("declarative language/preset defaults preserved in Vial storage OK");
}
int main(void) {
    test_declarative_defaults();
    test_extra_combos();
    assert(adapter_regression_main() == 0);
    test_web_protocol();
    test_stroke_delay();
    test_conversion_keys();
    test_immediate_sokuon();
    test_auto_ime_switch_protocol();
    test_output_options_protocol();
    test_rule_protocol();
    test_unlock_barrier();
    return 0;
}
