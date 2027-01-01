#ifndef OC_API_H
#define OC_API_H
#include <stddef.h>
int oc_get_mode(char *out, size_t cap);
int oc_get_screen(char *out, size_t cap);
int oc_set_screen(const char *screen);
int oc_read_config(const char *name, char **data, size_t *len);
int oc_read_file(const char *path, char **data, size_t *len, size_t limit);
int oc_moonraker_print_state(char *state, size_t state_cap, int *paused);
int oc_moonraker_print_state_for_mode(const char *mode, char *state, size_t state_cap, int *paused);
int oc_moonraker_busy_for_mode(const char *mode);
int oc_moonraker_gcode_for_mode(const char *mode, const char *script);
int oc_sync_zsafe(const char *current_mode);
int oc_change_mode(const char *target, char *message, size_t message_cap);
int oc_sync_remote_available(void);
int oc_resolve_ipv4_host(const char *host, char *ip, size_t ip_cap);
int oc_get_remote_host(char *host, size_t host_cap);
int oc_sync_before_mode(const char *target);
int oc_sync_item(const char *item, const char *mode);
int oc_collect_synchronization(char **json, size_t *len);
int oc_collect_dashboard(char **json, size_t *len);
int oc_collect_external_host(char **json, size_t *len);
int oc_collect_plugins(char **json, size_t *len);
/* plugins.c: the repository of a plugin of api-server_my_plugins.json that the catalog does not have */
int oc_own_plugin_url(const char *id, char *out, size_t cap);
int oc_collect_plugin_report(int check, char **json, size_t *len);
int oc_check_plugin_update(const char *id, char **json, size_t *len, int *status);
int oc_plugin_job_start(const char *body, char **json, size_t *len, int *status);
int oc_plugin_job_status(char **json, size_t *len);
int oc_plugin_job_input(const char *body, char **json, size_t *len, int *status);
/* auth.c: SSH account of the Creator. NULL if right, else the error */
const char *oc_check_login(const char *user, const char *password);
int oc_network_allowed(const char *address);
/* config.c: a printer with 256 MB of memory (HelixScreen is too big for it), and is HelixScreen there */
int oc_small_memory(void);
int oc_helix_installed(void);
/* config.c: the SBC on the USB port of the printer, the cable of the tunneled mode: 1 there, 0 not there, -1 cannot tell */
int oc_usb_sbc(void);
/* names.c: answers for opencreatorsoc.local while the tick "local-names" is on */
void oc_names_start(void);
int oc_names_on(void);
int oc_networks_get(const char *peer, char **json, size_t *len);
int oc_networks_set(const char *body, const char *peer, char **json, size_t *len, int *status);
int oc_job_field(const char *body, const char *key, char *out, size_t cap);
int oc_job_running(void);
int oc_job_run(const char *cmd, const char *meta);
/* commands.c: OpenCreator's startup/commands */
int oc_commands_list(char **json, size_t *len);
int oc_commands_run(const char *body, char **json, size_t *len, int *status);
void oc_handle_request(int fd, const char *peer, const char *request);
/* inject.c: OpenCreator integration in Mainsail and Fluidd */
void oc_inject_webuis(void);
void oc_inject_start(void);
/* bridge.c: canale generico SBC <-> Creator (data + cmd) */
int oc_bridge_valid_name(const char *k);
int oc_bridge_data_put(const char *key, const char *body, size_t n, char **json, size_t *len, int *status);
int oc_bridge_data_write(const char *key, const char *value);
int oc_bridge_data_get(const char *key, char **json, size_t *len, int *status);
int oc_bridge_data_delete(const char *key, char **json, size_t *len, int *status);
int oc_bridge_data_list(char **json, size_t *len, int *status);
int oc_bridge_cmd_list(char **json, size_t *len, int *status);
int oc_bridge_cmd_run(const char *name, const char *body, size_t n, int timeout_s, const char *peer, char **json, size_t *len, int *status);
/* setup.c: the SBC completes this machine, signed with the key of the link */
int oc_setup_request(const char *body, char **json, size_t *len);
int oc_remote_request(const char *method, const char *path, const char *ctype, const char *extra, const char *body, size_t bodylen, int timeout, char **data, size_t *len, int *status);
/* machine.c: the page "Creator + SBC" on the touchscreen (HappyScreen) */
void oc_machine_start(void);
char *oc_machine_choice(const char *body, int *status);     /* JSON, malloc'd. body NULL: GET */
#endif
