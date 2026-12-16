/*
 * Module self-registration table written by APP_MODULE_REGISTER().
 *
 * Same style as port/posix/posix_init_zephyr.ld: SECTION_PROLOGUE and
 * GROUP_LINK_IN come from the linker script preamble, so this fragment
 * needs no Zephyr header include.
 */
SECTION_PROLOGUE(app_module_reg_area,,SUBALIGN(4))
{
    _app_module_reg_list_start = .;
    KEEP(*(SORT_BY_NAME(._app_module_reg.static.*)));
    _app_module_reg_list_end = .;
} GROUP_LINK_IN(ROMABLE_REGION)
