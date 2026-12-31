// test_serial_assignment.cpp
// Unit tests for include/serial_assignment.h (issue #147): the dome and
// drive serial-consuming subsystems each pick one of two physical ports
// (Serial1 / Serial2-AUX_SERIAL); the only rule is they can't both claim the
// same port when both are active in a given build. Pure logic, no Arduino
// dependency.

#include "config/serial_assignment.h"
#include "config/serial_labels.h"
#include <unity.h>

void setUp(void)    {}
void tearDown(void) {}

// ---- serialPortToString() / serialPortFromString() ------------------------

void test_port_to_string_round_trip() {
    TEST_ASSERT_EQUAL_STRING("serial1", serialPortToString(SerialPortId::kSerial1));
    TEST_ASSERT_EQUAL_STRING("serial2", serialPortToString(SerialPortId::kSerial2));

    SerialPortId p;
    TEST_ASSERT_TRUE(serialPortFromString("serial1", &p));
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == p);
    TEST_ASSERT_TRUE(serialPortFromString("serial2", &p));
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == p);
}

void test_port_from_string_rejects_garbage() {
    SerialPortId p = SerialPortId::kSerial1;
    TEST_ASSERT_FALSE(serialPortFromString("serial3", &p));
    TEST_ASSERT_FALSE(serialPortFromString("", &p));
    TEST_ASSERT_FALSE(serialPortFromString("Serial1", &p));  // case-sensitive
    // Untouched on failure.
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == p);
}

// ---- validateSerialPortChange() --------------------------------------------

void test_validate_accepts_reselecting_own_current_port() {
    // Dome re-picks Serial1 while drive (active) already holds Serial2 --
    // always valid regardless of the other consumer, since re-selection
    // never changes who owns what.
    SerialPortValidationResult r = validateSerialPortChange(
        SerialConsumer::kDome, SerialPortId::kSerial1,
        /*otherConsumerActive=*/true, SerialPortId::kSerial2);
    TEST_ASSERT_TRUE(r.ok);
}

void test_validate_rejects_when_other_active_consumer_holds_requested_port() {
    // Drive wants Serial1, but dome (active) already has it.
    SerialPortValidationResult r = validateSerialPortChange(
        SerialConsumer::kDrive, SerialPortId::kSerial1,
        /*otherConsumerActive=*/true, SerialPortId::kSerial1);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_NOT_NULL(r.reason);
}

void test_validate_allows_same_port_when_other_consumer_is_inactive() {
    // e.g. a PWM-only drive doesn't consume a port at all -- nothing for
    // dome to conflict with, even though otherConsumerPort still holds
    // whatever default/inert value it was initialized to.
    SerialPortValidationResult r = validateSerialPortChange(
        SerialConsumer::kDome, SerialPortId::kSerial2,
        /*otherConsumerActive=*/false, SerialPortId::kSerial2);
    TEST_ASSERT_TRUE(r.ok);
}

void test_validate_allows_moving_to_a_port_the_other_consumer_just_vacated() {
    // Simulates: drive used to be on Serial1 but the caller already recorded
    // its move to Serial2 before dome's change is validated -- dome should
    // now be free to take Serial1.
    SerialPortValidationResult r = validateSerialPortChange(
        SerialConsumer::kDome, SerialPortId::kSerial1,
        /*otherConsumerActive=*/true, SerialPortId::kSerial2);
    TEST_ASSERT_TRUE(r.ok);
}

void test_validate_rejects_both_consumers_on_serial2() {
    SerialPortValidationResult r = validateSerialPortChange(
        SerialConsumer::kDrive, SerialPortId::kSerial2,
        /*otherConsumerActive=*/true, SerialPortId::kSerial2);
    TEST_ASSERT_FALSE(r.ok);
}

// ---- applySerialPortChange() -----------------------------------------------
// Live edits SWAP when both consumers are active (rejecting would make a swap
// impossible: each half conflicts with the other's not-yet-updated port);
// config.txt loading assigns unconditionally and leaves conflicts to
// AmidalaConfig::validateSerialPortAssignments().

void test_apply_live_swaps_when_requesting_the_other_consumers_port() {
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;
    bool swapped = applySerialPortChange(dome, drive, true, true,
                                         SerialConsumer::kDome, SerialPortId::kSerial2, false);
    TEST_ASSERT_TRUE(swapped);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == dome);
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == drive);
}

void test_apply_live_swap_works_from_the_drive_side_too() {
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;
    bool swapped = applySerialPortChange(dome, drive, true, true,
                                         SerialConsumer::kDrive, SerialPortId::kSerial1, false);
    TEST_ASSERT_TRUE(swapped);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == dome);
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == drive);
}

void test_apply_live_reselecting_own_port_changes_nothing() {
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;
    bool swapped = applySerialPortChange(dome, drive, true, true,
                                         SerialConsumer::kDome, SerialPortId::kSerial1, false);
    TEST_ASSERT_FALSE(swapped);
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == dome);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == drive);
}

void test_apply_live_moves_without_swapping_when_other_consumer_is_inactive() {
    // e.g. RoboClaw dome + PWM drive: drive's stored port is inert.
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;
    bool swapped = applySerialPortChange(dome, drive, true, false,
                                         SerialConsumer::kDome, SerialPortId::kSerial2, false);
    TEST_ASSERT_FALSE(swapped);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == dome);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == drive);  // inert value left alone
}

void test_apply_live_inactive_requester_does_not_drag_the_active_consumer() {
    // The (hidden) drive row on a PWM-drive build must never move the dome.
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;
    bool swapped = applySerialPortChange(dome, drive, true, false,
                                         SerialConsumer::kDrive, SerialPortId::kSerial1, false);
    TEST_ASSERT_FALSE(swapped);
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == dome);
}

void test_apply_loading_assigns_without_a_conflict_check() {
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;
    bool swapped = applySerialPortChange(dome, drive, true, true,
                                         SerialConsumer::kDome, SerialPortId::kSerial2, true);
    TEST_ASSERT_FALSE(swapped);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == dome);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == drive);  // untouched; the boot sweep resolves conflicts
}

// Regression: a swapped config.txt (domeserialport=serial2 then
// driveserialport=serial1, the order the keys are stored in) used to have
// both lines rejected at boot, each against the other's stale value.
void test_boot_load_of_a_swapped_pair_keeps_the_swap() {
    SerialPortId dome = SerialPortId::kSerial1, drive = SerialPortId::kSerial2;  // defaults
    applySerialPortChange(dome, drive, true, true, SerialConsumer::kDome,  SerialPortId::kSerial2, true);
    applySerialPortChange(dome, drive, true, true, SerialConsumer::kDrive, SerialPortId::kSerial1, true);
    TEST_ASSERT_TRUE(SerialPortId::kSerial2 == dome);
    TEST_ASSERT_TRUE(SerialPortId::kSerial1 == drive);
}

// ---- DroidPowerSense power board ports -------------------------------------

static SerialPortHolders holders(bool domeOn, SerialPortId dome, bool driveOn, SerialPortId drive,
                                 OptionalSerialPort d1 = OptionalSerialPort::kNone,
                                 OptionalSerialPort d2 = OptionalSerialPort::kNone) {
    SerialPortHolders h = {domeOn, dome, driveOn, drive, {d1, d2}};
    return h;
}

void test_optional_port_strings_round_trip() {
    OptionalSerialPort p = OptionalSerialPort::kSerial1;
    TEST_ASSERT_TRUE(optionalSerialPortFromString("none", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)p);
    TEST_ASSERT_TRUE(optionalSerialPortFromString("serial2", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)p);
    TEST_ASSERT_TRUE(optionalSerialPortFromString("serial1", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial1, (int)p);
    TEST_ASSERT_FALSE(optionalSerialPortFromString("serial3", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial1, (int)p);  // untouched
    TEST_ASSERT_EQUAL_STRING("none", optionalSerialPortToString(OptionalSerialPort::kNone));
    TEST_ASSERT_EQUAL_STRING("serial1", optionalSerialPortToString(OptionalSerialPort::kSerial1));
    TEST_ASSERT_EQUAL_STRING("serial2", optionalSerialPortToString(OptionalSerialPort::kSerial2));
    TEST_ASSERT_TRUE(optionalSerialPortFromString("wcb", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kWcb, (int)p);
    TEST_ASSERT_EQUAL_STRING("wcb", optionalSerialPortToString(OptionalSerialPort::kWcb));
}

// Behind a WCB, a board's lines come in on Serial 0: it holds neither port,
// both boards can be there, and a motor link may take any port.
void test_dps_behind_a_wcb_holds_no_port() {
    SerialPortHolders h = holders(true, SerialPortId::kSerial1, true, SerialPortId::kSerial2,
                                  OptionalSerialPort::kWcb, OptionalSerialPort::kWcb);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 1, OptionalSerialPort::kWcb).ok);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 2, OptionalSerialPort::kWcb).ok);
    TEST_ASSERT_FALSE(portClaimed(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2,
                                          OptionalSerialPort::kWcb, OptionalSerialPort::kWcb),
                                  SerialPortId::kSerial1));
    TEST_ASSERT_TRUE(validateMotorPortAgainstDps(h, SerialPortId::kSerial1).ok);
    TEST_ASSERT_TRUE(validateMotorPortAgainstDps(h, SerialPortId::kSerial2).ok);
    TEST_ASSERT_EQUAL(0, sanitizeDpsPorts(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kWcb, (int)h.dps[1]);
}

void test_dps_can_take_a_port_no_motor_holds() {
    // RoboClaw dome on Serial1, PWM drive (no serial).
    SerialPortHolders h = holders(true, SerialPortId::kSerial1, false, SerialPortId::kSerial2);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 1, OptionalSerialPort::kSerial2).ok);
    SerialPortValidationResult r = validateDpsPortChange(h, 1, OptionalSerialPort::kSerial1);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by the dome or drive", r.reason);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 1, OptionalSerialPort::kNone).ok);
    TEST_ASSERT_FALSE(validateDpsPortChange(h, 3, OptionalSerialPort::kNone).ok);
    TEST_ASSERT_FALSE(validateDpsPortChange(h, 0, OptionalSerialPort::kSerial2).ok);
}

void test_dps_slots_cant_share_a_port() {
    SerialPortHolders h = holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2,
                                  OptionalSerialPort::kSerial1);
    SerialPortValidationResult r = validateDpsPortChange(h, 2, OptionalSerialPort::kSerial1);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by the other power board", r.reason);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 2, OptionalSerialPort::kSerial2).ok);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 1, OptionalSerialPort::kSerial1).ok);  // its own
}

void test_motor_cant_move_onto_a_power_board_port() {
    SerialPortHolders h = holders(true, SerialPortId::kSerial1, false, SerialPortId::kSerial1,
                                  OptionalSerialPort::kNone, OptionalSerialPort::kSerial2);
    SerialPortValidationResult r = validateMotorPortAgainstDps(h, SerialPortId::kSerial2);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by a power board", r.reason);
    TEST_ASSERT_TRUE(validateMotorPortAgainstDps(h, SerialPortId::kSerial1).ok);
}

void test_claimed_ports() {
    SerialPortHolders h = holders(false, SerialPortId::kSerial1, true, SerialPortId::kSerial2,
                                  OptionalSerialPort::kSerial1);
    TEST_ASSERT_TRUE(portClaimed(h, SerialPortId::kSerial1));
    TEST_ASSERT_TRUE(portClaimed(h, SerialPortId::kSerial2));
    TEST_ASSERT_EQUAL(1, dpsSlotHolding(h, SerialPortId::kSerial1));
    TEST_ASSERT_EQUAL(0, dpsSlotHolding(h, SerialPortId::kSerial2));
    h.dps[0] = OptionalSerialPort::kNone;
    TEST_ASSERT_FALSE(portClaimed(h, SerialPortId::kSerial1));  // inactive dome holds nothing
}

void test_sanitize_drops_conflicting_power_boards() {
    // Hand-edited file: both boards on Serial2, the drive on Serial1.
    SerialPortHolders h = holders(false, SerialPortId::kSerial2, true, SerialPortId::kSerial1,
                                  OptionalSerialPort::kSerial2, OptionalSerialPort::kSerial2);
    TEST_ASSERT_EQUAL(0x2, sanitizeDpsPorts(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)h.dps[0]);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.dps[1]);

    h = holders(true, SerialPortId::kSerial1, true, SerialPortId::kSerial2,
                OptionalSerialPort::kSerial1, OptionalSerialPort::kSerial2);
    TEST_ASSERT_EQUAL(0x3, sanitizeDpsPorts(h));
    TEST_ASSERT_EQUAL(0, sanitizeDpsPorts(h));  // nothing left to fix
}

void test_apply_dps_port_change_checks_live_but_not_while_loading() {
    SerialPortHolders h = holders(true, SerialPortId::kSerial1, false, SerialPortId::kSerial2);
    OptionalSerialPort stored = OptionalSerialPort::kNone;
    SerialPortValidationResult r = applyDpsPortChange(h, 1, OptionalSerialPort::kSerial1, false, &stored);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)stored);
    TEST_ASSERT_TRUE(applyDpsPortChange(h, 1, OptionalSerialPort::kSerial2, false, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)stored);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)h.dps[0]);
    // Loading: assigned as written, sanitized afterwards.
    TEST_ASSERT_TRUE(applyDpsPortChange(h, 2, OptionalSerialPort::kSerial1, true, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial1, (int)stored);
    TEST_ASSERT_FALSE(applyDpsPortChange(h, 3, OptionalSerialPort::kNone, true, &stored).ok);
}

// ---- Pololu Maestro port (issue #275) ---------------------------------------

static SerialPortHolders withMaestro(SerialPortHolders h, OptionalSerialPort m) {
    h.maestro = m;
    return h;
}

void test_maestro_port_strings_exclude_wcb() {
    OptionalSerialPort p = OptionalSerialPort::kNone;
    TEST_ASSERT_TRUE(maestroPortFromString("serial2", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)p);
    TEST_ASSERT_TRUE(maestroPortFromString("none", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)p);
    // A Maestro on a WCB takes the WCB's own ;M commands instead.
    TEST_ASSERT_FALSE(maestroPortFromString("wcb", &p));
    TEST_ASSERT_FALSE(maestroPortFromString("serial3", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)p);  // untouched
}

void test_maestro_takes_a_free_port_only() {
    // Dome on Serial 2, drive needs no port: Serial 1 is free.
    SerialPortHolders h = holders(true, SerialPortId::kSerial2, false, SerialPortId::kSerial2);
    TEST_ASSERT_TRUE(validateMaestroPortChange(h, OptionalSerialPort::kSerial1).ok);
    TEST_ASSERT_TRUE(validateMaestroPortChange(h, OptionalSerialPort::kNone).ok);
    SerialPortValidationResult r = validateMaestroPortChange(h, OptionalSerialPort::kSerial2);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by the dome or drive", r.reason);
    // A power board on Serial 1 takes it.
    h = holders(true, SerialPortId::kSerial2, false, SerialPortId::kSerial2, OptionalSerialPort::kSerial1);
    r = validateMaestroPortChange(h, OptionalSerialPort::kSerial1);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by a power board", r.reason);
    TEST_ASSERT_FALSE(validateMaestroPortChange(h, OptionalSerialPort::kWcb).ok);
}

void test_nothing_else_moves_onto_the_maestros_port() {
    SerialPortHolders h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2),
                                      OptionalSerialPort::kSerial1);
    SerialPortValidationResult r = validateDpsPortChange(h, 1, OptionalSerialPort::kSerial1);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by the Maestro", r.reason);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 1, OptionalSerialPort::kSerial2).ok);
    r = validateMotorPortAgainstDps(h, SerialPortId::kSerial1);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("port already used by the Maestro", r.reason);
    TEST_ASSERT_TRUE(validateMotorPortAgainstDps(h, SerialPortId::kSerial2).ok);
}

// The Serial Monitor and Commands page keep off a Maestro's port.
void test_the_maestros_port_is_claimed() {
    SerialPortHolders h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2),
                                      OptionalSerialPort::kSerial2);
    TEST_ASSERT_TRUE(portClaimed(h, SerialPortId::kSerial2));
    TEST_ASSERT_FALSE(portClaimed(h, SerialPortId::kSerial1));
    TEST_ASSERT_TRUE(maestroHoldsPort(h, SerialPortId::kSerial2));
}

// ---- A Maestro on the main serial port (maestroport=main) -------------------

void test_main_port_is_the_maestros_alone() {
    OptionalSerialPort p = OptionalSerialPort::kNone;
    TEST_ASSERT_TRUE(maestroPortFromString("main", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kMain, (int)p);
    TEST_ASSERT_EQUAL_STRING("main", optionalSerialPortToString(OptionalSerialPort::kMain));
    // A power board can't be set to it, from config.txt or the web.
    p = OptionalSerialPort::kNone;
    TEST_ASSERT_FALSE(optionalSerialPortFromString("main", &p));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)p);
    SerialPortHolders h = holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2);
    SerialPortValidationResult r = validateDpsPortChange(h, 1, OptionalSerialPort::kMain);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("a power board can't use the main serial port", r.reason);
}

void test_maestro_takes_the_main_port_when_nothing_needs_it() {
    // Both reassignable ports held by motor links: the main port still works.
    SerialPortHolders h = holders(true, SerialPortId::kSerial1, true, SerialPortId::kSerial2);
    TEST_ASSERT_TRUE(validateMaestroPortChange(h, OptionalSerialPort::kMain).ok);
    OptionalSerialPort stored = OptionalSerialPort::kNone;
    TEST_ASSERT_TRUE(applyMaestroPortChange(h, OptionalSerialPort::kMain, false, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kMain, (int)stored);
    // It claims neither reassignable port.
    TEST_ASSERT_FALSE(maestroHoldsPort(h, SerialPortId::kSerial1));
    TEST_ASSERT_FALSE(maestroHoldsPort(h, SerialPortId::kSerial2));
}

void test_maestro_refused_the_main_port_while_hcr_or_a_wcb_power_board_needs_it() {
    SerialPortHolders h = holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2);
    h.hcrAudio = true;
    SerialPortValidationResult r = validateMaestroPortChange(h, OptionalSerialPort::kMain);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("the main serial port is the HCR's: set audio to none first", r.reason);
    OptionalSerialPort stored = OptionalSerialPort::kNone;
    TEST_ASSERT_FALSE(applyMaestroPortChange(h, OptionalSerialPort::kMain, false, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)stored);
    // Serial 1 is still fine with HCR audio.
    TEST_ASSERT_TRUE(validateMaestroPortChange(h, OptionalSerialPort::kSerial1).ok);

    h = holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2,
                OptionalSerialPort::kNone, OptionalSerialPort::kWcb);
    r = validateMaestroPortChange(h, OptionalSerialPort::kMain);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("a power board behind a WCB uses the main serial port", r.reason);
}

void test_nothing_else_takes_the_main_port_from_the_maestro() {
    SerialPortHolders h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2),
                                      OptionalSerialPort::kMain);
    SerialPortValidationResult r = validateDpsPortChange(h, 2, OptionalSerialPort::kWcb);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("the main serial port is the Maestro's", r.reason);
    // Serial 1 and 2 are still free for a power board.
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 2, OptionalSerialPort::kSerial2).ok);
    r = validateHcrAudio(h);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_EQUAL_STRING("the main serial port is the Maestro's: move the Maestro first", r.reason);
    // Anywhere else, HCR audio is fine.
    h.maestro = OptionalSerialPort::kSerial1;
    TEST_ASSERT_TRUE(validateHcrAudio(h).ok);
    TEST_ASSERT_TRUE(validateDpsPortChange(h, 2, OptionalSerialPort::kWcb).ok);
}

// A hand-edited config.txt (or one written before audio was switched) can
// load both: the Maestro gives way, as it does on Serial 1 and 2.
void test_sanitize_moves_the_maestro_off_a_needed_main_port() {
    SerialPortHolders h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2),
                                      OptionalSerialPort::kMain);
    TEST_ASSERT_FALSE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kMain, (int)h.maestro);
    h.hcrAudio = true;
    TEST_ASSERT_TRUE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.maestro);

    h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2,
                            OptionalSerialPort::kWcb, OptionalSerialPort::kNone),
                    OptionalSerialPort::kMain);
    TEST_ASSERT_EQUAL_UINT8(0, sanitizeDpsPorts(h));  // the power board stays behind its WCB
    TEST_ASSERT_TRUE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.maestro);
}

// After loading, the Maestro gives way to a motor link and to a power board.
void test_sanitize_turns_off_a_conflicting_maestro() {
    SerialPortHolders h = withMaestro(holders(true, SerialPortId::kSerial1, false, SerialPortId::kSerial2),
                                      OptionalSerialPort::kSerial1);
    TEST_ASSERT_TRUE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.maestro);

    h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2,
                            OptionalSerialPort::kNone, OptionalSerialPort::kSerial2),
                    OptionalSerialPort::kSerial2);
    TEST_ASSERT_EQUAL_UINT8(0, sanitizeDpsPorts(h));  // the power board keeps its port
    TEST_ASSERT_TRUE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.maestro);

    // A free port, or none, stays as it is.
    h = withMaestro(holders(false, SerialPortId::kSerial1, false, SerialPortId::kSerial2),
                    OptionalSerialPort::kSerial2);
    TEST_ASSERT_FALSE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)h.maestro);
    h.maestro = OptionalSerialPort::kNone;
    TEST_ASSERT_FALSE(sanitizeMaestroPort(h));
    // "wcb" can't be loaded, but if it got in it's turned off.
    h.maestro = OptionalSerialPort::kWcb;
    TEST_ASSERT_TRUE(sanitizeMaestroPort(h));
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.maestro);
}

void test_apply_maestro_port_change_checks_live_but_not_while_loading() {
    SerialPortHolders h = holders(true, SerialPortId::kSerial1, false, SerialPortId::kSerial2);
    OptionalSerialPort stored = OptionalSerialPort::kNone;
    // Live: the dome's port is refused and nothing changes.
    TEST_ASSERT_FALSE(applyMaestroPortChange(h, OptionalSerialPort::kSerial1, false, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)stored);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kNone, (int)h.maestro);
    TEST_ASSERT_TRUE(applyMaestroPortChange(h, OptionalSerialPort::kSerial2, false, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)stored);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial2, (int)h.maestro);
    // Loading: assigned as written (sanitizeMaestroPort() sorts it out after).
    TEST_ASSERT_TRUE(applyMaestroPortChange(h, OptionalSerialPort::kSerial1, true, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial1, (int)stored);
    // "wcb" is refused either way.
    TEST_ASSERT_FALSE(applyMaestroPortChange(h, OptionalSerialPort::kWcb, true, &stored).ok);
    TEST_ASSERT_EQUAL((int)OptionalSerialPort::kSerial1, (int)stored);
}

void test_labels_are_v1s_silkscreen_names() {
    TEST_ASSERT_EQUAL_STRING("Serial 1", serialPortLabel(SerialPortId::kSerial1));
    TEST_ASSERT_EQUAL_STRING("Serial 2", serialPortLabel(SerialPortId::kSerial2));
    TEST_ASSERT_EQUAL_STRING("Serial 1", optionalSerialPortLabel(OptionalSerialPort::kSerial1));
    TEST_ASSERT_EQUAL_STRING("Serial 2", optionalSerialPortLabel(OptionalSerialPort::kSerial2));
    TEST_ASSERT_EQUAL_STRING("Serial 0", optionalSerialPortLabel(OptionalSerialPort::kMain));
    TEST_ASSERT_EQUAL_STRING("wcb", optionalSerialPortLabel(OptionalSerialPort::kWcb));
    TEST_ASSERT_EQUAL_STRING("none", optionalSerialPortLabel(OptionalSerialPort::kNone));
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();

    RUN_TEST(test_port_to_string_round_trip);
    RUN_TEST(test_port_from_string_rejects_garbage);

    RUN_TEST(test_validate_accepts_reselecting_own_current_port);
    RUN_TEST(test_validate_rejects_when_other_active_consumer_holds_requested_port);
    RUN_TEST(test_validate_allows_same_port_when_other_consumer_is_inactive);
    RUN_TEST(test_validate_allows_moving_to_a_port_the_other_consumer_just_vacated);
    RUN_TEST(test_validate_rejects_both_consumers_on_serial2);
    RUN_TEST(test_apply_live_swaps_when_requesting_the_other_consumers_port);
    RUN_TEST(test_apply_live_swap_works_from_the_drive_side_too);
    RUN_TEST(test_apply_live_reselecting_own_port_changes_nothing);
    RUN_TEST(test_apply_live_moves_without_swapping_when_other_consumer_is_inactive);
    RUN_TEST(test_apply_live_inactive_requester_does_not_drag_the_active_consumer);
    RUN_TEST(test_apply_loading_assigns_without_a_conflict_check);
    RUN_TEST(test_boot_load_of_a_swapped_pair_keeps_the_swap);

    RUN_TEST(test_optional_port_strings_round_trip);
    RUN_TEST(test_dps_behind_a_wcb_holds_no_port);
    RUN_TEST(test_dps_can_take_a_port_no_motor_holds);
    RUN_TEST(test_dps_slots_cant_share_a_port);
    RUN_TEST(test_motor_cant_move_onto_a_power_board_port);
    RUN_TEST(test_claimed_ports);
    RUN_TEST(test_sanitize_drops_conflicting_power_boards);
    RUN_TEST(test_apply_dps_port_change_checks_live_but_not_while_loading);

    RUN_TEST(test_maestro_port_strings_exclude_wcb);
    RUN_TEST(test_maestro_takes_a_free_port_only);
    RUN_TEST(test_nothing_else_moves_onto_the_maestros_port);
    RUN_TEST(test_the_maestros_port_is_claimed);
    RUN_TEST(test_sanitize_turns_off_a_conflicting_maestro);
    RUN_TEST(test_main_port_is_the_maestros_alone);
    RUN_TEST(test_maestro_takes_the_main_port_when_nothing_needs_it);
    RUN_TEST(test_maestro_refused_the_main_port_while_hcr_or_a_wcb_power_board_needs_it);
    RUN_TEST(test_nothing_else_takes_the_main_port_from_the_maestro);
    RUN_TEST(test_sanitize_moves_the_maestro_off_a_needed_main_port);
    RUN_TEST(test_apply_maestro_port_change_checks_live_but_not_while_loading);
    RUN_TEST(test_labels_are_v1s_silkscreen_names);
    return UNITY_END();
}
