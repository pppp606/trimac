#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/gpio.h>

#include "host_slots.h"
#include "leds.h"

LOG_MODULE_REGISTER(leds, LOG_LEVEL_INF);

#define BLINK_MS 400

struct led_pair {
	struct gpio_dt_spec sel;	/* green */
	struct gpio_dt_spec att;	/* blue  */
};

static const struct led_pair leds[HOST_SLOT_COUNT] = {
	{
		.sel = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(sel_a), gpios, {0}),
		.att = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(att_a), gpios, {0}),
	},
	{
		.sel = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(sel_b), gpios, {0}),
		.att = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(att_b), gpios, {0}),
	},
	{
		.sel = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(sel_c), gpios, {0}),
		.att = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(att_c), gpios, {0}),
	},
};

static bool hold_active;
static uint8_t selected_slot;
static uint8_t pairing_slot = HOST_SLOT_COUNT;	/* none */
static bool attention[HOST_SLOT_COUNT];
static bool blink_phase;

static void refresh(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(blink_work, refresh);

static void set(const struct gpio_dt_spec *spec, bool on)
{
	if (spec->port != NULL) {
		gpio_pin_set_dt(spec, on ? 1 : 0);
	}
}

static void refresh(struct k_work *work)
{
	bool pairing = pairing_slot < HOST_SLOT_COUNT;

	/*
	 * A manual hold writes pins directly; ignore the normal display
	 * until it is released so the two cannot fight over a pin.
	 */
	if (hold_active) {
		return;
	}

	if (pairing) {
		blink_phase = !blink_phase;
	} else {
		blink_phase = false;
	}

	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		bool green;

		if (i == pairing_slot) {
			/* pairing wins over selection: it needs action */
			green = blink_phase;
		} else {
			green = (i == selected_slot);
		}

		set(&leds[i].sel, green);
		set(&leds[i].att, attention[i]);
	}

	/* only keep a timer running while something has to blink */
	if (pairing) {
		k_work_reschedule(&blink_work, K_MSEC(BLINK_MS));
	}
}

static void update(void)
{
	k_work_reschedule(&blink_work, K_NO_WAIT);
}

int leds_init(void)
{
	size_t ready = 0;

	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		const struct gpio_dt_spec *pins[] = {
			&leds[i].sel, &leds[i].att,
		};

		for (size_t p = 0; p < ARRAY_SIZE(pins); p++) {
			if (pins[p]->port == NULL) {
				continue;
			}
			if (!gpio_is_ready_dt(pins[p])) {
				LOG_ERR("slot %c: LED GPIO not ready",
					'A' + i);
				continue;
			}
			if (gpio_pin_configure_dt(pins[p],
						  GPIO_OUTPUT_INACTIVE)) {
				LOG_ERR("slot %c: LED configure failed",
					'A' + i);
				continue;
			}
			ready++;
		}
	}

	if (ready == 0) {
		LOG_INF("no status LEDs configured");
		return -ENODEV;
	}

	LOG_INF("%u status LED%s ready", (unsigned int)ready,
		ready == 1 ? "" : "s");
	update();
	return 0;
}

void leds_set_selected(uint8_t slot)
{
	if (slot >= HOST_SLOT_COUNT) {
		return;
	}
	selected_slot = slot;
	update();
}

void leds_set_pairing(uint8_t slot, bool pairing)
{
	if (pairing) {
		if (slot >= HOST_SLOT_COUNT) {
			return;
		}
		pairing_slot = slot;
	} else if (slot == pairing_slot || slot >= HOST_SLOT_COUNT) {
		pairing_slot = HOST_SLOT_COUNT;
	}
	update();
}

void leds_set_attention(uint8_t slot, bool waiting)
{
	if (slot >= HOST_SLOT_COUNT) {
		return;
	}
	attention[slot] = waiting;
	update();
}

void leds_hold(uint8_t slot, bool blue)
{
	if (slot >= HOST_SLOT_COUNT) {
		return;
	}

	/* stop the normal display from fighting the held LED */
	hold_active = true;
	k_work_cancel_delayable(&blink_work);
	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		set(&leds[i].sel, false);
		set(&leds[i].att, false);
	}

	set(blue ? &leds[slot].att : &leds[slot].sel, true);
}

/* Read back what each LED pin is actually driving right now. */
void leds_dump(void)
{
	static const char *const names[2][HOST_SLOT_COUNT] = {
		{ "D3 green A", "D4 green B", "D5 green C" },
		{ "D7 blue  A", "D8 blue  B", "D9 blue  C" },
	};

	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		const struct gpio_dt_spec *pins[] = {
			&leds[i].sel, &leds[i].att,
		};

		for (size_t p = 0; p < ARRAY_SIZE(pins); p++) {
			if (pins[p]->port == NULL) {
				LOG_INF("%s: not configured", names[p][i]);
				continue;
			}
			LOG_INF("%s: port %s pin %u = %d",
				names[p][i], pins[p]->port->name,
				pins[p]->pin,
				gpio_pin_get_dt(pins[p]));
		}
	}
}

void leds_hold_all(void)
{
	hold_active = true;
	k_work_cancel_delayable(&blink_work);
	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		set(&leds[i].sel, true);
		set(&leds[i].att, true);
	}
}

/* Drive every pin low and keep it there - a true blackout. */
void leds_hold_none(void)
{
	hold_active = true;
	k_work_cancel_delayable(&blink_work);
	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		set(&leds[i].sel, false);
		set(&leds[i].att, false);
	}
}

void leds_hold_clear(void)
{
	hold_active = false;

	/* clear every pin first: refresh() only turns things on */
	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		set(&leds[i].sel, false);
		set(&leds[i].att, false);
	}
	update();
}

static void selftest_fn(struct k_work *work)
{
	static const struct {
		const struct gpio_dt_spec *spec;
		const char *what;
	} order[] = {
		{ &leds[0].sel, "D3 green  - slot A selected" },
		{ &leds[1].sel, "D4 green  - slot B selected" },
		{ &leds[2].sel, "D5 green  - slot C selected" },
		{ &leds[0].att, "D7 blue   - slot A attention" },
		{ &leds[1].att, "D8 blue   - slot B attention" },
		{ &leds[2].att, "D9 blue   - slot C attention" },
	};

	/* blank everything first so only one LED is ever lit */
	hold_active = true;
	k_work_cancel_delayable(&blink_work);
	for (uint8_t i = 0; i < HOST_SLOT_COUNT; i++) {
		set(&leds[i].sel, false);
		set(&leds[i].att, false);
	}

	for (size_t i = 0; i < ARRAY_SIZE(order); i++) {
		LOG_INF("selftest: %s", order[i].what);
		set(order[i].spec, true);
		k_sleep(K_MSEC(1200));
		set(order[i].spec, false);
	}

	LOG_INF("selftest: done - back to normal display");
	hold_active = false;
	update();
}

static K_WORK_DEFINE(selftest_work, selftest_fn);

void leds_selftest(void)
{
	k_work_submit(&selftest_work);
}
