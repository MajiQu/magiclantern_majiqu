static char __module_string_a_name [] MODULE_STRINGS_SECTION = "Name";
static char __module_string_a_value[] MODULE_STRINGS_SECTION = "Loss recorder";
static char __module_string_b_name [] MODULE_STRINGS_SECTION = "Author";
static char __module_string_b_value[] MODULE_STRINGS_SECTION = "MajiQu";
static char __module_string_c_name [] MODULE_STRINGS_SECTION = "License";
static char __module_string_c_value[] MODULE_STRINGS_SECTION = "GPL";
static char __module_string_d_name [] MODULE_STRINGS_SECTION = "Summary";
static char __module_string_d_value[] MODULE_STRINGS_SECTION = "Loss recorder (recon) for the preview from RAM";
static char __module_string_e_name [] MODULE_STRINGS_SECTION = "Description";
static char __module_string_e_value[] MODULE_STRINGS_SECTION = 
    "Recon module: during a long LiveView in the 5.7K 2.46 reading with\n"
    "the 1x3 Full preview from RAM, records every capture loss (the RAW\n"
    "capture of a frame still running at the next frame start = one pink /\n"
    "mosaic preview frame) with the frame timeline from lvfix, the exposure\n"
    "of the frame, the sensor temperature and magenta points on the LCD.\n"
    "Read only while sampling; blocks are appended to ML/LOGS/LOSSREC.TXT:\n"
    "a summary 2 minutes after the start and then every 5 minutes, and a\n"
    "loss block a few seconds after each loss (60 blocks at most), so the\n"
    "camera can be switched off at any time. Nothing is written during REC\n"
    "or after a power-switch event.\n"
    "\n"
;

#define MODULE_STRINGS() \
  MODULE_STRINGS_START() \
    MODULE_STRING(__module_string_a_name, __module_string_a_value) \
    MODULE_STRING(__module_string_b_name, __module_string_b_value) \
    MODULE_STRING(__module_string_c_name, __module_string_c_value) \
    MODULE_STRING(__module_string_d_name, __module_string_d_value) \
    MODULE_STRING(__module_string_e_name, __module_string_e_value) \
  MODULE_STRINGS_END()
