#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/gpio.h>

#include "buttons.h"

LOG_MODULE_REGISTER(buttons, LOG_LEVEL_INF);

#define DEBOUNCE_MS   30
/*
 * Long press re-pairs the slot, which drops its bond - that Mac then
 * has to be paired again. Three seconds is long enough that it cannot
 * be reached by holding a key a bit too long while switching.
 */
#define LONG_PRESS_MS 3000
#define TICK_MS       500

struct button {
	struct gpio_dt_spec gpio;
	struct gpio_callback cb;
	struct k_work_delayable work;
	int64_t pressed_at;
	bool held;		/* press confirmed, still down */
	bool repaired;		/* long press already fired */
	uint8_t slot;
};

#define BUTTON_ENTRY(node_id, slot_idx)					\
	{								\
		.gpio = GPIO_DT_SPEC_GET_OR(node_id, gpios, {0}),	\
		.slot = slot_idx,					\
	}

static struct button buttons[] = {
	BUTTON_ENTRY(DT_NODELABEL(host_a), 0),
	BUTTON_ENTRY(DT_NODELABEL(host_b), 1),
	BUTTON_ENTRY(DT_NODELABEL(host_c), 2),
};

static button_slot_cb_t on_select;
static button_repair_cb_t on_repair;
static button_kbd_pair_cb_t on_kbd_pair;

/* Suppresses per-button actions once the all-buttons gesture wins. */
static bool combo_fired;

/*
 * Count buttons we are actively tracking as held. Deliberately not a
 * fresh GPIO read: a press is only real once it has survived
 * debouncing, and mixing raw reads with tracked state made ordinary
 * presses look like the all-buttons gesture.
 */
static size_t buttons_held(void)
{
	size_t n = 0;

	for (size_t i = 0; i < ARRAY_SIZE(buttons); i++) {
		if (buttons[i].held) {
			n++;
		}
	}
	return n;
}

static void button_work_fn(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct button *btn = CONTAINER_OF(dwork, struct button, work);
	bool down = gpio_pin_get_dt(&btn->gpio) == 1;
	int64_t held_ms;

	if (!btn->held) {
		if (!down) {
			return;		/* bounce, not a real press */
		}
		/* press confirmed: act immediately, keep watching */
		btn->held = true;
		btn->repaired = false;
		btn->pressed_at = k_uptime_get();

		/*
		 * Switching happens on press. The all-buttons gesture is
		 * decided later, on the hold timer, so a plain press is
		 * never delayed waiting to see if more buttons follow.
		 */
		if (!combo_fired) {
			LOG_INF("[button] host %c selected", 'A' + btn->slot);
			if (on_select != NULL) {
				on_select(btn->slot);
			}
		}
		k_work_reschedule(&btn->work, K_MSEC(TICK_MS));
		return;
	}

	if (!down) {
		btn->held = false;	/* released */
		if (buttons_held() == 0) {
			combo_fired = false;
		}
		return;
	}

	held_ms = k_uptime_get() - btn->pressed_at;

	/*
	 * Keep the timer running after firing an action. It is the only
	 * thing that notices the release, and without it `held` and
	 * `combo_fired` stay set - which silently ignores every later
	 * press.
	 */

	/* all buttons held together: pair a new input keyboard */
	if (!combo_fired && buttons_held() == ARRAY_SIZE(buttons) &&
	    held_ms >= LONG_PRESS_MS) {
		combo_fired = true;
		LOG_INF("[button] all buttons held %d s: pairing a new "
			"keyboard", LONG_PRESS_MS / 1000);
		if (on_kbd_pair != NULL) {
			on_kbd_pair();
		}
		k_work_reschedule(&btn->work, K_MSEC(TICK_MS));
		return;
	}

	if (combo_fired) {
		k_work_reschedule(&btn->work, K_MSEC(TICK_MS));
		return;
	}

	if (!btn->repaired && held_ms >= LONG_PRESS_MS) {
		btn->repaired = true;
		LOG_INF("[button] host %c held %d s: re-pairing",
			'A' + btn->slot, LONG_PRESS_MS / 1000);
		if (on_repair != NULL) {
			on_repair(btn->slot);
		}
		k_work_reschedule(&btn->work, K_MSEC(TICK_MS));
		return;
	}

	if (!btn->repaired) {
		int64_t left = (LONG_PRESS_MS - held_ms + 999) / 1000;

		if (left > 0) {
			LOG_INF("[button] host %c: keep holding %lld s to "
				"re-pair", 'A' + btn->slot, left);
		}
	}
	k_work_reschedule(&btn->work, K_MSEC(TICK_MS));
}

static void button_isr(const struct device *port,
		       struct gpio_callback *cb, uint32_t pins)
{
	struct button *btn = CONTAINER_OF(cb, struct button, cb);

	if (btn->held) {
		/*
		 * A fresh press edge while we still think the button is
		 * down means the release was missed. Recover rather than
		 * ignore, so one lost edge cannot wedge the buttons.
		 */
		if (gpio_pin_get_dt(&btn->gpio) != 1) {
			btn->held = false;
			if (buttons_held() == 0) {
				combo_fired = false;
			}
		} else {
			return;	/* genuinely still held */
		}
	}
	k_work_reschedule(&btn->work, K_MSEC(DEBOUNCE_MS));
}

int buttons_init(button_slot_cb_t select_cb, button_repair_cb_t repair_cb,
		 button_kbd_pair_cb_t kbd_pair_cb)
{
	size_t ready = 0;

	on_select = select_cb;
	on_repair = repair_cb;
	on_kbd_pair = kbd_pair_cb;

	for (size_t i = 0; i < ARRAY_SIZE(buttons); i++) {
		struct button *btn = &buttons[i];
		int err;

		if (btn->gpio.port == NULL) {
			continue;	/* not present in devicetree */
		}
		if (!gpio_is_ready_dt(&btn->gpio)) {
			LOG_ERR("[button] slot %c GPIO not ready",
				'A' + btn->slot);
			continue;
		}

		k_work_init_delayable(&btn->work, button_work_fn);

		err = gpio_pin_configure_dt(&btn->gpio, GPIO_INPUT);
		if (err) {
			LOG_ERR("[button] configure failed (err %d)", err);
			continue;
		}
		err = gpio_pin_interrupt_configure_dt(&btn->gpio,
						      GPIO_INT_EDGE_TO_ACTIVE);
		if (err) {
			LOG_ERR("[button] interrupt setup failed (err %d)",
				err);
			continue;
		}

		gpio_init_callback(&btn->cb, button_isr,
				   BIT(btn->gpio.pin));
		gpio_add_callback(btn->gpio.port, &btn->cb);
		ready++;
	}

	if (ready == 0) {
		LOG_INF("[button] no host-select buttons configured");
		return -ENODEV;
	}

	LOG_INF("[button] %u host-select button%s ready "
		"(hold %d s to re-pair)", (unsigned int)ready,
		ready == 1 ? "" : "s", LONG_PRESS_MS / 1000);
	return 0;
}
