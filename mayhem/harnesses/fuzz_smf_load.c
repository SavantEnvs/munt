/* Fuzz the Standard MIDI File loader bundled with mt32emu-smf2wav (modified libsmf):
 *   smf_load_from_memory -> MThd/MTrk chunk parsing, VLQs, running status, SysEx / meta events,
 *   the tempo map (smf_tempo.c) and event decoding (smf_decode.c).
 * After a successful load, the events are walked the way mt32emu-smf2wav's playFile() does
 * (smf_get_next_event + the sysex/metadata classifiers), and every event is decoded.
 *
 * libsmf reports malformed files with g_critical/g_warning; a no-op GLib log handler is installed
 * once (read-only afterwards) so they neither flood stderr nor depend on G_DEBUG. Nothing else is
 * kept across inputs.
 */
#include <stddef.h>
#include <stdint.h>
#include <glib.h>

#include "smf.h"

static void silent_log(const gchar *domain, GLogLevelFlags level, const gchar *message, gpointer user) {
	(void)domain; (void)level; (void)message; (void)user;
}

static void install_log_handler(void) {
	static int installed = 0;
	if (!installed) {
		g_log_set_default_handler(silent_log, NULL);
		installed = 1;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	smf_t *smf;
	smf_event_t *event;
	char *text;
	int count = 0;

	install_log_handler();
	if (size > 0x7fffffff) return -1;
	smf = smf_load_from_memory(data, (int)size);
	if (smf == NULL) return 0;

	text = smf_decode(smf);
	g_free(text);

	while ((event = smf_get_next_event(smf)) != NULL && count++ < 100000) {
		if (smf_event_is_metadata(event)) {
			text = smf_event_extract_text(event);
			g_free(text);
		} else if (smf_event_is_sysex(event)) {
			(void)smf_event_is_unterminated_sysex(event);
		} else if (smf_event_is_sysex_continuation(event)) {
			(void)smf_event_is_unterminated_sysex(event);
		}
		text = smf_event_decode(event);
		g_free(text);
	}
	(void)smf_get_length_pulses(smf);
	smf_delete(smf);
	return 0;
}
