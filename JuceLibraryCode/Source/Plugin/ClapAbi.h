// =============================================================================
//  Open Grid - the subset of the CLAP 1.x C ABI the native CLAP host uses.
//  Layouts follow the CLAP specification (https://github.com/free-audio/clap, MIT). Only plain C structs, no code.
//  If the official headers are available, define OG_USE_OFFICIAL_CLAP and put clap/ on the include path instead.
// =============================================================================
#pragma once
#ifdef OG_USE_OFFICIAL_CLAP
 #include <clap/clap.h>
#else
#include <cstdint>
#include <cstddef>

extern "C" {
#if defined (_WIN32)
 #define CLAP_ABI __cdecl
#else
 #define CLAP_ABI
#endif

typedef uint32_t clap_id;
static const clap_id CLAP_INVALID_ID = UINT32_MAX;
enum { CLAP_NAME_SIZE = 256, CLAP_PATH_SIZE = 1024 };

typedef struct clap_version { uint32_t major, minor, revision; } clap_version_t;
#define CLAP_VERSION_INIT { 1, 2, 0 }
static inline bool clap_version_is_compatible (clap_version_t v) { return v.major >= 1; }

struct clap_host;
struct clap_plugin;

typedef struct clap_plugin_descriptor
{
    clap_version_t clap_version;
    const char* id; const char* name; const char* vendor; const char* url; const char* manual_url;
    const char* support_url; const char* version; const char* description;
    const char* const* features;
} clap_plugin_descriptor_t;

typedef struct clap_host
{
    clap_version_t clap_version;
    void* host_data;
    const char* name; const char* vendor; const char* url; const char* version;
    const void* (CLAP_ABI* get_extension) (const struct clap_host*, const char* extension_id);
    void (CLAP_ABI* request_restart) (const struct clap_host*);
    void (CLAP_ABI* request_process) (const struct clap_host*);
    void (CLAP_ABI* request_callback) (const struct clap_host*);
} clap_host_t;

// ---- events ----
typedef struct clap_event_header { uint32_t size; uint32_t time; uint16_t space_id; uint16_t type; uint32_t flags; } clap_event_header_t;
static const uint16_t CLAP_CORE_EVENT_SPACE_ID = 0;
enum { CLAP_EVENT_IS_LIVE = 1 << 0, CLAP_EVENT_DONT_RECORD = 1 << 1 };
enum
{
    CLAP_EVENT_NOTE_ON = 0, CLAP_EVENT_NOTE_OFF = 1, CLAP_EVENT_NOTE_CHOKE = 2, CLAP_EVENT_NOTE_END = 3, CLAP_EVENT_NOTE_EXPRESSION = 4,
    CLAP_EVENT_PARAM_VALUE = 5, CLAP_EVENT_PARAM_MOD = 6, CLAP_EVENT_PARAM_GESTURE_BEGIN = 7, CLAP_EVENT_PARAM_GESTURE_END = 8,
    CLAP_EVENT_TRANSPORT = 9, CLAP_EVENT_MIDI = 10, CLAP_EVENT_MIDI_SYSEX = 11, CLAP_EVENT_MIDI2 = 12
};
typedef struct clap_event_note { clap_event_header_t header; int32_t note_id; int16_t port_index; int16_t channel; int16_t key; double velocity; } clap_event_note_t;
typedef struct clap_event_param_value
{
    clap_event_header_t header; clap_id param_id; void* cookie; int32_t note_id; int16_t port_index; int16_t channel; int16_t key; double value;
} clap_event_param_value_t;
typedef struct clap_event_midi { clap_event_header_t header; uint16_t port_index; uint8_t data[3]; } clap_event_midi_t;

typedef struct clap_input_events
{
    void* ctx;
    uint32_t (CLAP_ABI* size) (const struct clap_input_events*);
    const clap_event_header_t* (CLAP_ABI* get) (const struct clap_input_events*, uint32_t index);
} clap_input_events_t;
typedef struct clap_output_events
{
    void* ctx;
    bool (CLAP_ABI* try_push) (const struct clap_output_events*, const clap_event_header_t*);
} clap_output_events_t;

// ---- process ----
typedef struct clap_audio_buffer { float** data32; double** data64; uint32_t channel_count; uint32_t latency; uint64_t constant_mask; } clap_audio_buffer_t;
typedef int64_t clap_beattime;
typedef int64_t clap_sectime;
static const int64_t CLAP_BEATTIME_FACTOR = 1LL << 31;
static const int64_t CLAP_SECTIME_FACTOR = 1LL << 31;
enum
{
    CLAP_TRANSPORT_HAS_TEMPO = 1 << 0, CLAP_TRANSPORT_HAS_BEATS_TIMELINE = 1 << 1, CLAP_TRANSPORT_HAS_SECONDS_TIMELINE = 1 << 2,
    CLAP_TRANSPORT_HAS_TIME_SIGNATURE = 1 << 3, CLAP_TRANSPORT_IS_PLAYING = 1 << 4, CLAP_TRANSPORT_IS_RECORDING = 1 << 5,
    CLAP_TRANSPORT_IS_LOOP_ACTIVE = 1 << 6, CLAP_TRANSPORT_IS_WITHIN_PRE_ROLL = 1 << 7
};
typedef struct clap_event_transport
{
    clap_event_header_t header;
    uint32_t flags;
    clap_beattime song_pos_beats; clap_sectime song_pos_seconds;
    double tempo; double tempo_inc;
    clap_beattime loop_start_beats, loop_end_beats; clap_sectime loop_start_seconds, loop_end_seconds;
    clap_beattime bar_start; int32_t bar_number;
    uint16_t tsig_num, tsig_denom;
} clap_event_transport_t;
enum { CLAP_NOTE_EXPRESSION_VOLUME = 0, CLAP_NOTE_EXPRESSION_PAN = 1, CLAP_NOTE_EXPRESSION_TUNING = 2, CLAP_NOTE_EXPRESSION_VIBRATO = 3,
       CLAP_NOTE_EXPRESSION_EXPRESSION = 4, CLAP_NOTE_EXPRESSION_BRIGHTNESS = 5, CLAP_NOTE_EXPRESSION_PRESSURE = 6 };
typedef int32_t clap_note_expression;
typedef struct clap_event_note_expression
{
    clap_event_header_t header; clap_note_expression expression_id; int32_t note_id; int16_t port_index; int16_t channel; int16_t key; double value;
} clap_event_note_expression_t;
typedef struct clap_process
{
    int64_t steady_time; uint32_t frames_count; const clap_event_transport_t* transport;
    const clap_audio_buffer_t* audio_inputs; clap_audio_buffer_t* audio_outputs;
    uint32_t audio_inputs_count; uint32_t audio_outputs_count;
    const clap_input_events_t* in_events; const clap_output_events_t* out_events;
} clap_process_t;
typedef int32_t clap_process_status;
enum { CLAP_PROCESS_ERROR = 0, CLAP_PROCESS_CONTINUE = 1, CLAP_PROCESS_CONTINUE_IF_NOT_QUIET = 2, CLAP_PROCESS_TAIL = 3, CLAP_PROCESS_SLEEP = 4 };

typedef struct clap_plugin
{
    const clap_plugin_descriptor_t* desc;
    void* plugin_data;
    bool (CLAP_ABI* init) (const struct clap_plugin*);
    void (CLAP_ABI* destroy) (const struct clap_plugin*);
    bool (CLAP_ABI* activate) (const struct clap_plugin*, double sample_rate, uint32_t min_frames_count, uint32_t max_frames_count);
    void (CLAP_ABI* deactivate) (const struct clap_plugin*);
    bool (CLAP_ABI* start_processing) (const struct clap_plugin*);
    void (CLAP_ABI* stop_processing) (const struct clap_plugin*);
    void (CLAP_ABI* reset) (const struct clap_plugin*);
    clap_process_status (CLAP_ABI* process) (const struct clap_plugin*, const clap_process_t*);
    const void* (CLAP_ABI* get_extension) (const struct clap_plugin*, const char* id);
    void (CLAP_ABI* on_main_thread) (const struct clap_plugin*);
} clap_plugin_t;

// ---- entry / factory ----
typedef struct clap_plugin_entry
{
    clap_version_t clap_version;
    bool (CLAP_ABI* init) (const char* plugin_path);
    void (CLAP_ABI* deinit) (void);
    const void* (CLAP_ABI* get_factory) (const char* factory_id);
} clap_plugin_entry_t;
static const char CLAP_PLUGIN_FACTORY_ID[] = "clap.plugin-factory";
typedef struct clap_plugin_factory
{
    uint32_t (CLAP_ABI* get_plugin_count) (const struct clap_plugin_factory*);
    const clap_plugin_descriptor_t* (CLAP_ABI* get_plugin_descriptor) (const struct clap_plugin_factory*, uint32_t index);
    const clap_plugin_t* (CLAP_ABI* create_plugin) (const struct clap_plugin_factory*, const clap_host_t* host, const char* plugin_id);
} clap_plugin_factory_t;

// ---- extensions ----
static const char CLAP_EXT_PARAMS[] = "clap.params";
enum { CLAP_PARAM_IS_STEPPED = 1 << 0, CLAP_PARAM_IS_PERIODIC = 1 << 1, CLAP_PARAM_IS_HIDDEN = 1 << 2, CLAP_PARAM_IS_READONLY = 1 << 3,
       CLAP_PARAM_IS_BYPASS = 1 << 4, CLAP_PARAM_IS_AUTOMATABLE = 1 << 5 };
typedef struct clap_param_info
{
    clap_id id; uint32_t flags; void* cookie; char name[CLAP_NAME_SIZE]; char module[CLAP_PATH_SIZE];
    double min_value, max_value, default_value;
} clap_param_info_t;
typedef struct clap_plugin_params
{
    uint32_t (CLAP_ABI* count) (const clap_plugin_t*);
    bool (CLAP_ABI* get_info) (const clap_plugin_t*, uint32_t param_index, clap_param_info_t*);
    bool (CLAP_ABI* get_value) (const clap_plugin_t*, clap_id, double* out_value);
    bool (CLAP_ABI* value_to_text) (const clap_plugin_t*, clap_id, double value, char* out_buffer, uint32_t size);
    bool (CLAP_ABI* text_to_value) (const clap_plugin_t*, clap_id, const char* text, double* out_value);
    void (CLAP_ABI* flush) (const clap_plugin_t*, const clap_input_events_t* in, const clap_output_events_t* out);
} clap_plugin_params_t;
typedef struct clap_host_params
{
    void (CLAP_ABI* rescan) (const clap_host_t*, uint32_t flags);
    void (CLAP_ABI* clear) (const clap_host_t*, clap_id param_id, uint32_t flags);
    void (CLAP_ABI* request_flush) (const clap_host_t*);
} clap_host_params_t;

static const char CLAP_EXT_AUDIO_PORTS[] = "clap.audio-ports";
typedef struct clap_audio_port_info
{
    clap_id id; char name[CLAP_NAME_SIZE]; uint32_t flags; uint32_t channel_count; const char* port_type; clap_id in_place_pair;
} clap_audio_port_info_t;
typedef struct clap_plugin_audio_ports
{
    uint32_t (CLAP_ABI* count) (const clap_plugin_t*, bool is_input);
    bool (CLAP_ABI* get) (const clap_plugin_t*, uint32_t index, bool is_input, clap_audio_port_info_t*);
} clap_plugin_audio_ports_t;

static const char CLAP_EXT_NOTE_PORTS[] = "clap.note-ports";
enum { CLAP_NOTE_DIALECT_CLAP = 1 << 0, CLAP_NOTE_DIALECT_MIDI = 1 << 1, CLAP_NOTE_DIALECT_MIDI_MPE = 1 << 2, CLAP_NOTE_DIALECT_MIDI2 = 1 << 3 };
typedef struct clap_note_port_info { clap_id id; uint32_t supported_dialects; uint32_t preferred_dialect; char name[CLAP_NAME_SIZE]; } clap_note_port_info_t;
typedef struct clap_plugin_note_ports
{
    uint32_t (CLAP_ABI* count) (const clap_plugin_t*, bool is_input);
    bool (CLAP_ABI* get) (const clap_plugin_t*, uint32_t index, bool is_input, clap_note_port_info_t*);
} clap_plugin_note_ports_t;

static const char CLAP_EXT_STATE[] = "clap.state";
typedef struct clap_ostream { void* ctx; int64_t (CLAP_ABI* write) (const struct clap_ostream*, const void* buffer, uint64_t size); } clap_ostream_t;
typedef struct clap_istream { void* ctx; int64_t (CLAP_ABI* read) (const struct clap_istream*, void* buffer, uint64_t size); } clap_istream_t;
typedef struct clap_plugin_state
{
    bool (CLAP_ABI* save) (const clap_plugin_t*, const clap_ostream_t*);
    bool (CLAP_ABI* load) (const clap_plugin_t*, const clap_istream_t*);
} clap_plugin_state_t;

static const char CLAP_EXT_LATENCY[] = "clap.latency";
typedef struct clap_plugin_latency { uint32_t (CLAP_ABI* get) (const clap_plugin_t*); } clap_plugin_latency_t;
static const char CLAP_EXT_TAIL[] = "clap.tail";
typedef struct clap_plugin_tail { uint32_t (CLAP_ABI* get) (const clap_plugin_t*); } clap_plugin_tail_t;

static const char CLAP_EXT_GUI[] = "clap.gui";
static const char CLAP_WINDOW_API_WIN32[] = "win32";
static const char CLAP_WINDOW_API_COCOA[] = "cocoa";
static const char CLAP_WINDOW_API_X11[] = "x11";
typedef struct clap_window { const char* api; union { void* cocoa; unsigned long x11; void* win32; void* ptr; }; } clap_window_t;
typedef struct clap_gui_resize_hints { bool can_resize_horizontally, can_resize_vertically, preserve_aspect_ratio; uint32_t aspect_ratio_width, aspect_ratio_height; } clap_gui_resize_hints_t;
typedef struct clap_plugin_gui
{
    bool (CLAP_ABI* is_api_supported) (const clap_plugin_t*, const char* api, bool is_floating);
    bool (CLAP_ABI* get_preferred_api) (const clap_plugin_t*, const char** api, bool* is_floating);
    bool (CLAP_ABI* create) (const clap_plugin_t*, const char* api, bool is_floating);
    void (CLAP_ABI* destroy) (const clap_plugin_t*);
    bool (CLAP_ABI* set_scale) (const clap_plugin_t*, double scale);
    bool (CLAP_ABI* get_size) (const clap_plugin_t*, uint32_t* width, uint32_t* height);
    bool (CLAP_ABI* can_resize) (const clap_plugin_t*);
    bool (CLAP_ABI* get_resize_hints) (const clap_plugin_t*, clap_gui_resize_hints_t*);
    bool (CLAP_ABI* adjust_size) (const clap_plugin_t*, uint32_t* width, uint32_t* height);
    bool (CLAP_ABI* set_size) (const clap_plugin_t*, uint32_t width, uint32_t height);
    bool (CLAP_ABI* set_parent) (const clap_plugin_t*, const clap_window_t* window);
    bool (CLAP_ABI* set_transient) (const clap_plugin_t*, const clap_window_t* window);
    void (CLAP_ABI* suggest_title) (const clap_plugin_t*, const char* title);
    bool (CLAP_ABI* show) (const clap_plugin_t*);
    bool (CLAP_ABI* hide) (const clap_plugin_t*);
} clap_plugin_gui_t;
typedef struct clap_host_gui
{
    void (CLAP_ABI* resize_hints_changed) (const clap_host_t*);
    bool (CLAP_ABI* request_resize) (const clap_host_t*, uint32_t width, uint32_t height);
    bool (CLAP_ABI* request_show) (const clap_host_t*);
    bool (CLAP_ABI* request_hide) (const clap_host_t*);
    void (CLAP_ABI* closed) (const clap_host_t*, bool was_destroyed);
} clap_host_gui_t;

static const char CLAP_EXT_LOG[] = "clap.log";
typedef int32_t clap_log_severity;
typedef struct clap_host_log { void (CLAP_ABI* log) (const clap_host_t*, clap_log_severity, const char* msg); } clap_host_log_t;
static const char CLAP_EXT_THREAD_CHECK[] = "clap.thread-check";
typedef struct clap_host_thread_check
{
    bool (CLAP_ABI* is_main_thread) (const clap_host_t*);
    bool (CLAP_ABI* is_audio_thread) (const clap_host_t*);
} clap_host_thread_check_t;
static const char CLAP_EXT_LATENCY_HOST[] = "clap.latency";
typedef struct clap_host_latency { void (CLAP_ABI* changed) (const clap_host_t*); } clap_host_latency_t;
// ---- presets (CLAP 1.2: preset discovery factory + preset-load extension) ----
static const char CLAP_PRESET_DISCOVERY_FACTORY_ID[] = "clap.preset-discovery-factory/2";
static const char CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT[] = "clap.preset-discovery-factory/draft-2";
static const char CLAP_EXT_PRESET_LOAD[] = "clap.preset-load/2";
static const char CLAP_EXT_PRESET_LOAD_COMPAT[] = "clap.preset-load.draft/2";
enum { CLAP_PRESET_DISCOVERY_LOCATION_FILE = 0, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN = 1 };
typedef uint64_t clap_timestamp;
typedef struct clap_universal_plugin_id { const char* abi; const char* id; } clap_universal_plugin_id_t;
typedef struct clap_preset_discovery_metadata_receiver
{
    void* receiver_data;
    void (CLAP_ABI* on_error) (const struct clap_preset_discovery_metadata_receiver*, int32_t os_error, const char* error_message);
    bool (CLAP_ABI* begin_preset) (const struct clap_preset_discovery_metadata_receiver*, const char* name, const char* load_key);
    void (CLAP_ABI* add_plugin_id) (const struct clap_preset_discovery_metadata_receiver*, const clap_universal_plugin_id_t*);
    void (CLAP_ABI* set_soundpack_id) (const struct clap_preset_discovery_metadata_receiver*, const char*);
    void (CLAP_ABI* set_flags) (const struct clap_preset_discovery_metadata_receiver*, uint32_t);
    void (CLAP_ABI* add_creator) (const struct clap_preset_discovery_metadata_receiver*, const char*);
    void (CLAP_ABI* set_description) (const struct clap_preset_discovery_metadata_receiver*, const char*);
    void (CLAP_ABI* set_timestamps) (const struct clap_preset_discovery_metadata_receiver*, clap_timestamp, clap_timestamp);
    void (CLAP_ABI* add_feature) (const struct clap_preset_discovery_metadata_receiver*, const char*);
    void (CLAP_ABI* add_extra_info) (const struct clap_preset_discovery_metadata_receiver*, const char* key, const char* value);
} clap_preset_discovery_metadata_receiver_t;
typedef struct clap_preset_discovery_filetype { const char* name; const char* description; const char* file_extension; } clap_preset_discovery_filetype_t;
typedef struct clap_preset_discovery_location { uint32_t flags; const char* name; uint32_t kind; const char* location; } clap_preset_discovery_location_t;
typedef struct clap_preset_discovery_soundpack clap_preset_discovery_soundpack_t;
typedef struct clap_preset_discovery_indexer
{
    clap_version_t clap_version;
    const char* name; const char* vendor; const char* url; const char* version;
    void* indexer_data;
    bool (CLAP_ABI* declare_filetype) (const struct clap_preset_discovery_indexer*, const clap_preset_discovery_filetype_t*);
    bool (CLAP_ABI* declare_location) (const struct clap_preset_discovery_indexer*, const clap_preset_discovery_location_t*);
    bool (CLAP_ABI* declare_soundpack) (const struct clap_preset_discovery_indexer*, const clap_preset_discovery_soundpack_t*);
    const void* (CLAP_ABI* get_extension) (const struct clap_preset_discovery_indexer*, const char* extension_id);
} clap_preset_discovery_indexer_t;
typedef struct clap_preset_discovery_provider_descriptor { clap_version_t clap_version; const char* id; const char* name; const char* vendor; } clap_preset_discovery_provider_descriptor_t;
typedef struct clap_preset_discovery_provider
{
    const clap_preset_discovery_provider_descriptor_t* desc;
    void* provider_data;
    bool (CLAP_ABI* init) (const struct clap_preset_discovery_provider*);
    void (CLAP_ABI* destroy) (const struct clap_preset_discovery_provider*);
    bool (CLAP_ABI* get_metadata) (const struct clap_preset_discovery_provider*, uint32_t location_kind, const char* location, const clap_preset_discovery_metadata_receiver_t*);
    const void* (CLAP_ABI* get_extension) (const struct clap_preset_discovery_provider*, const char* extension_id);
} clap_preset_discovery_provider_t;
typedef struct clap_preset_discovery_factory
{
    uint32_t (CLAP_ABI* count) (const struct clap_preset_discovery_factory*);
    const clap_preset_discovery_provider_descriptor_t* (CLAP_ABI* get_descriptor) (const struct clap_preset_discovery_factory*, uint32_t index);
    const clap_preset_discovery_provider_t* (CLAP_ABI* create) (const struct clap_preset_discovery_factory*, const clap_preset_discovery_indexer_t*, const char* provider_id);
} clap_preset_discovery_factory_t;
typedef struct clap_plugin_preset_load
{
    bool (CLAP_ABI* from_location) (const clap_plugin_t*, uint32_t location_kind, const char* location, const char* load_key);
} clap_plugin_preset_load_t;
static const char CLAP_EXT_NOTE_PORTS_HOST[] = "clap.note-ports";
typedef struct clap_host_note_ports
{
    uint32_t (CLAP_ABI* supported_dialects) (const clap_host_t*);
    void (CLAP_ABI* rescan) (const clap_host_t*, uint32_t flags);
} clap_host_note_ports_t;
typedef struct clap_host_audio_ports
{
    bool (CLAP_ABI* is_rescan_flag_supported) (const clap_host_t*, uint32_t flag);
    void (CLAP_ABI* rescan) (const clap_host_t*, uint32_t flags);
} clap_host_audio_ports_t;
} // extern "C"
#endif
