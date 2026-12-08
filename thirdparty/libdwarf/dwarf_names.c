/* Generated routines, do not edit. */
/* Generated for source version 2.3.1 */

/* BEGIN FILE */

#include "dwarf.h"

#include "libdwarf.h"

/* ARGSUSED */
int
dwarf_get_FORM_name (unsigned int val,
    const char ** s_out)
{
    switch (val) {
    case DW_FORM_addr:
        *s_out = "DW_FORM_addr";
        return DW_DLV_OK;
    case DW_FORM_block2:
        *s_out = "DW_FORM_block2";
        return DW_DLV_OK;
    case DW_FORM_block4:
        *s_out = "DW_FORM_block4";
        return DW_DLV_OK;
    case DW_FORM_data2:
        *s_out = "DW_FORM_data2";
        return DW_DLV_OK;
    case DW_FORM_data4:
        *s_out = "DW_FORM_data4";
        return DW_DLV_OK;
    case DW_FORM_data8:
        *s_out = "DW_FORM_data8";
        return DW_DLV_OK;
    case DW_FORM_string:
        *s_out = "DW_FORM_string";
        return DW_DLV_OK;
    case DW_FORM_block:
        *s_out = "DW_FORM_block";
        return DW_DLV_OK;
    case DW_FORM_block1:
        *s_out = "DW_FORM_block1";
        return DW_DLV_OK;
    case DW_FORM_data1:
        *s_out = "DW_FORM_data1";
        return DW_DLV_OK;
    case DW_FORM_flag:
        *s_out = "DW_FORM_flag";
        return DW_DLV_OK;
    case DW_FORM_sdata:
        *s_out = "DW_FORM_sdata";
        return DW_DLV_OK;
    case DW_FORM_strp:
        *s_out = "DW_FORM_strp";
        return DW_DLV_OK;
    case DW_FORM_udata:
        *s_out = "DW_FORM_udata";
        return DW_DLV_OK;
    case DW_FORM_ref_addr:
        *s_out = "DW_FORM_ref_addr";
        return DW_DLV_OK;
    case DW_FORM_ref1:
        *s_out = "DW_FORM_ref1";
        return DW_DLV_OK;
    case DW_FORM_ref2:
        *s_out = "DW_FORM_ref2";
        return DW_DLV_OK;
    case DW_FORM_ref4:
        *s_out = "DW_FORM_ref4";
        return DW_DLV_OK;
    case DW_FORM_ref8:
        *s_out = "DW_FORM_ref8";
        return DW_DLV_OK;
    case DW_FORM_ref_udata:
        *s_out = "DW_FORM_ref_udata";
        return DW_DLV_OK;
    case DW_FORM_indirect:
        *s_out = "DW_FORM_indirect";
        return DW_DLV_OK;
    case DW_FORM_sec_offset:
        *s_out = "DW_FORM_sec_offset";
        return DW_DLV_OK;
    case DW_FORM_exprloc:
        *s_out = "DW_FORM_exprloc";
        return DW_DLV_OK;
    case DW_FORM_flag_present:
        *s_out = "DW_FORM_flag_present";
        return DW_DLV_OK;
    case DW_FORM_strx:
        *s_out = "DW_FORM_strx";
        return DW_DLV_OK;
    case DW_FORM_addrx:
        *s_out = "DW_FORM_addrx";
        return DW_DLV_OK;
    case DW_FORM_ref_sup4:
        *s_out = "DW_FORM_ref_sup4";
        return DW_DLV_OK;
    case DW_FORM_strp_sup:
        *s_out = "DW_FORM_strp_sup";
        return DW_DLV_OK;
    case DW_FORM_data16:
        *s_out = "DW_FORM_data16";
        return DW_DLV_OK;
    case DW_FORM_line_strp:
        *s_out = "DW_FORM_line_strp";
        return DW_DLV_OK;
    case DW_FORM_ref_sig8:
        *s_out = "DW_FORM_ref_sig8";
        return DW_DLV_OK;
    case DW_FORM_implicit_const:
        *s_out = "DW_FORM_implicit_const";
        return DW_DLV_OK;
    case DW_FORM_loclistx:
        *s_out = "DW_FORM_loclistx";
        return DW_DLV_OK;
    case DW_FORM_rnglistx:
        *s_out = "DW_FORM_rnglistx";
        return DW_DLV_OK;
    case DW_FORM_ref_sup8:
        *s_out = "DW_FORM_ref_sup8";
        return DW_DLV_OK;
    case DW_FORM_strx1:
        *s_out = "DW_FORM_strx1";
        return DW_DLV_OK;
    case DW_FORM_strx2:
        *s_out = "DW_FORM_strx2";
        return DW_DLV_OK;
    case DW_FORM_strx3:
        *s_out = "DW_FORM_strx3";
        return DW_DLV_OK;
    case DW_FORM_strx4:
        *s_out = "DW_FORM_strx4";
        return DW_DLV_OK;
    case DW_FORM_addrx1:
        *s_out = "DW_FORM_addrx1";
        return DW_DLV_OK;
    case DW_FORM_addrx2:
        *s_out = "DW_FORM_addrx2";
        return DW_DLV_OK;
    case DW_FORM_addrx3:
        *s_out = "DW_FORM_addrx3";
        return DW_DLV_OK;
    case DW_FORM_addrx4:
        *s_out = "DW_FORM_addrx4";
        return DW_DLV_OK;
    case DW_FORM_GNU_addr_index:
        *s_out = "DW_FORM_GNU_addr_index";
        return DW_DLV_OK;
    case DW_FORM_GNU_str_index:
        *s_out = "DW_FORM_GNU_str_index";
        return DW_DLV_OK;
    case DW_FORM_GNU_ref_alt:
        *s_out = "DW_FORM_GNU_ref_alt";
        return DW_DLV_OK;
    case DW_FORM_GNU_strp_alt:
        *s_out = "DW_FORM_GNU_strp_alt";
        return DW_DLV_OK;
    case DW_FORM_LLVM_addrx_offset:
        *s_out = "DW_FORM_LLVM_addrx_offset";
        return DW_DLV_OK;
    default: break;
    }
    return DW_DLV_NO_ENTRY;
}
/* ARGSUSED */
int
dwarf_get_AT_name (unsigned int val,
    const char ** s_out)
{
    switch (val) {
    case DW_AT_sibling:
        *s_out = "DW_AT_sibling";
        return DW_DLV_OK;
    case DW_AT_location:
        *s_out = "DW_AT_location";
        return DW_DLV_OK;
    case DW_AT_name:
        *s_out = "DW_AT_name";
        return DW_DLV_OK;
    case DW_AT_ordering:
        *s_out = "DW_AT_ordering";
        return DW_DLV_OK;
    case DW_AT_subscr_data:
        *s_out = "DW_AT_subscr_data";
        return DW_DLV_OK;
    case DW_AT_byte_size:
        *s_out = "DW_AT_byte_size";
        return DW_DLV_OK;
    case DW_AT_bit_offset:
        *s_out = "DW_AT_bit_offset";
        return DW_DLV_OK;
    case DW_AT_bit_size:
        *s_out = "DW_AT_bit_size";
        return DW_DLV_OK;
    case DW_AT_element_list:
        *s_out = "DW_AT_element_list";
        return DW_DLV_OK;
    case DW_AT_stmt_list:
        *s_out = "DW_AT_stmt_list";
        return DW_DLV_OK;
    case DW_AT_low_pc:
        *s_out = "DW_AT_low_pc";
        return DW_DLV_OK;
    case DW_AT_high_pc:
        *s_out = "DW_AT_high_pc";
        return DW_DLV_OK;
    case DW_AT_language:
        *s_out = "DW_AT_language";
        return DW_DLV_OK;
    case DW_AT_member:
        *s_out = "DW_AT_member";
        return DW_DLV_OK;
    case DW_AT_discr:
        *s_out = "DW_AT_discr";
        return DW_DLV_OK;
    case DW_AT_discr_value:
        *s_out = "DW_AT_discr_value";
        return DW_DLV_OK;
    case DW_AT_visibility:
        *s_out = "DW_AT_visibility";
        return DW_DLV_OK;
    case DW_AT_import:
        *s_out = "DW_AT_import";
        return DW_DLV_OK;
    case DW_AT_string_length:
        *s_out = "DW_AT_string_length";
        return DW_DLV_OK;
    case DW_AT_common_reference:
        *s_out = "DW_AT_common_reference";
        return DW_DLV_OK;
    case DW_AT_comp_dir:
        *s_out = "DW_AT_comp_dir";
        return DW_DLV_OK;
    case DW_AT_const_value:
        *s_out = "DW_AT_const_value";
        return DW_DLV_OK;
    case DW_AT_containing_type:
        *s_out = "DW_AT_containing_type";
        return DW_DLV_OK;
    case DW_AT_default_value:
        *s_out = "DW_AT_default_value";
        return DW_DLV_OK;
    case DW_AT_inline:
        *s_out = "DW_AT_inline";
        return DW_DLV_OK;
    case DW_AT_is_optional:
        *s_out = "DW_AT_is_optional";
        return DW_DLV_OK;
    case DW_AT_lower_bound:
        *s_out = "DW_AT_lower_bound";
        return DW_DLV_OK;
    case DW_AT_producer:
        *s_out = "DW_AT_producer";
        return DW_DLV_OK;
    case DW_AT_prototyped:
        *s_out = "DW_AT_prototyped";
        return DW_DLV_OK;
    case DW_AT_return_addr:
        *s_out = "DW_AT_return_addr";
        return DW_DLV_OK;
    case DW_AT_start_scope:
        *s_out = "DW_AT_start_scope";
        return DW_DLV_OK;
    case DW_AT_bit_stride:
        *s_out = "DW_AT_bit_stride";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2e. DW_AT_stride_size */
    case DW_AT_upper_bound:
        *s_out = "DW_AT_upper_bound";
        return DW_DLV_OK;
    case DW_AT_abstract_origin:
        *s_out = "DW_AT_abstract_origin";
        return DW_DLV_OK;
    case DW_AT_accessibility:
        *s_out = "DW_AT_accessibility";
        return DW_DLV_OK;
    case DW_AT_address_class:
        *s_out = "DW_AT_address_class";
        return DW_DLV_OK;
    case DW_AT_artificial:
        *s_out = "DW_AT_artificial";
        return DW_DLV_OK;
    case DW_AT_base_types:
        *s_out = "DW_AT_base_types";
        return DW_DLV_OK;
    case DW_AT_calling_convention:
        *s_out = "DW_AT_calling_convention";
        return DW_DLV_OK;
    case DW_AT_count:
        *s_out = "DW_AT_count";
        return DW_DLV_OK;
    case DW_AT_data_member_location:
        *s_out = "DW_AT_data_member_location";
        return DW_DLV_OK;
    case DW_AT_decl_column:
        *s_out = "DW_AT_decl_column";
        return DW_DLV_OK;
    case DW_AT_decl_file:
        *s_out = "DW_AT_decl_file";
        return DW_DLV_OK;
    case DW_AT_decl_line:
        *s_out = "DW_AT_decl_line";
        return DW_DLV_OK;
    case DW_AT_declaration:
        *s_out = "DW_AT_declaration";
        return DW_DLV_OK;
    case DW_AT_discr_list:
        *s_out = "DW_AT_discr_list";
        return DW_DLV_OK;
    case DW_AT_encoding:
        *s_out = "DW_AT_encoding";
        return DW_DLV_OK;
    case DW_AT_external:
        *s_out = "DW_AT_external";
        return DW_DLV_OK;
    case DW_AT_frame_base:
        *s_out = "DW_AT_frame_base";
        return DW_DLV_OK;
    case DW_AT_friend:
        *s_out = "DW_AT_friend";
        return DW_DLV_OK;
    case DW_AT_identifier_case:
        *s_out = "DW_AT_identifier_case";
        return DW_DLV_OK;
    case DW_AT_macro_info:
        *s_out = "DW_AT_macro_info";
        return DW_DLV_OK;
    case DW_AT_namelist_item:
        *s_out = "DW_AT_namelist_item";
        return DW_DLV_OK;
    case DW_AT_priority:
        *s_out = "DW_AT_priority";
        return DW_DLV_OK;
    case DW_AT_segment:
        *s_out = "DW_AT_segment";
        return DW_DLV_OK;
    case DW_AT_specification:
        *s_out = "DW_AT_specification";
        return DW_DLV_OK;
    case DW_AT_static_link:
        *s_out = "DW_AT_static_link";
        return DW_DLV_OK;
    case DW_AT_type:
        *s_out = "DW_AT_type";
        return DW_DLV_OK;
    case DW_AT_use_location:
        *s_out = "DW_AT_use_location";
        return DW_DLV_OK;
    case DW_AT_variable_parameter:
        *s_out = "DW_AT_variable_parameter";
        return DW_DLV_OK;
    case DW_AT_virtuality:
        *s_out = "DW_AT_virtuality";
        return DW_DLV_OK;
    case DW_AT_vtable_elem_location:
        *s_out = "DW_AT_vtable_elem_location";
        return DW_DLV_OK;
    case DW_AT_allocated:
        *s_out = "DW_AT_allocated";
        return DW_DLV_OK;
    case DW_AT_associated:
        *s_out = "DW_AT_associated";
        return DW_DLV_OK;
    case DW_AT_data_location:
        *s_out = "DW_AT_data_location";
        return DW_DLV_OK;
    case DW_AT_byte_stride:
        *s_out = "DW_AT_byte_stride";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x51. DW_AT_stride */
    case DW_AT_entry_pc:
        *s_out = "DW_AT_entry_pc";
        return DW_DLV_OK;
    case DW_AT_use_UTF8:
        *s_out = "DW_AT_use_UTF8";
        return DW_DLV_OK;
    case DW_AT_extension:
        *s_out = "DW_AT_extension";
        return DW_DLV_OK;
    case DW_AT_ranges:
        *s_out = "DW_AT_ranges";
        return DW_DLV_OK;
    case DW_AT_trampoline:
        *s_out = "DW_AT_trampoline";
        return DW_DLV_OK;
    case DW_AT_call_column:
        *s_out = "DW_AT_call_column";
        return DW_DLV_OK;
    case DW_AT_call_file:
        *s_out = "DW_AT_call_file";
        return DW_DLV_OK;
    case DW_AT_call_line:
        *s_out = "DW_AT_call_line";
        return DW_DLV_OK;
    case DW_AT_description:
        *s_out = "DW_AT_description";
        return DW_DLV_OK;
    case DW_AT_binary_scale:
        *s_out = "DW_AT_binary_scale";
        return DW_DLV_OK;
    case DW_AT_decimal_scale:
        *s_out = "DW_AT_decimal_scale";
        return DW_DLV_OK;
    case DW_AT_small:
        *s_out = "DW_AT_small";
        return DW_DLV_OK;
    case DW_AT_decimal_sign:
        *s_out = "DW_AT_decimal_sign";
        return DW_DLV_OK;
    case DW_AT_digit_count:
        *s_out = "DW_AT_digit_count";
        return DW_DLV_OK;
    case DW_AT_picture_string:
        *s_out = "DW_AT_picture_string";
        return DW_DLV_OK;
    case DW_AT_mutable:
        *s_out = "DW_AT_mutable";
        return DW_DLV_OK;
    case DW_AT_threads_scaled:
        *s_out = "DW_AT_threads_scaled";
        return DW_DLV_OK;
    case DW_AT_explicit:
        *s_out = "DW_AT_explicit";
        return DW_DLV_OK;
    case DW_AT_object_pointer:
        *s_out = "DW_AT_object_pointer";
        return DW_DLV_OK;
    case DW_AT_endianity:
        *s_out = "DW_AT_endianity";
        return DW_DLV_OK;
    case DW_AT_elemental:
        *s_out = "DW_AT_elemental";
        return DW_DLV_OK;
    case DW_AT_pure:
        *s_out = "DW_AT_pure";
        return DW_DLV_OK;
    case DW_AT_recursive:
        *s_out = "DW_AT_recursive";
        return DW_DLV_OK;
    case DW_AT_signature:
        *s_out = "DW_AT_signature";
        return DW_DLV_OK;
    case DW_AT_main_subprogram:
        *s_out = "DW_AT_main_subprogram";
        return DW_DLV_OK;
    case DW_AT_data_bit_offset:
        *s_out = "DW_AT_data_bit_offset";
        return DW_DLV_OK;
    case DW_AT_const_expr:
        *s_out = "DW_AT_const_expr";
        return DW_DLV_OK;
    case DW_AT_enum_class:
        *s_out = "DW_AT_enum_class";
        return DW_DLV_OK;
    case DW_AT_linkage_name:
        *s_out = "DW_AT_linkage_name";
        return DW_DLV_OK;
    case DW_AT_string_length_bit_size:
        *s_out = "DW_AT_string_length_bit_size";
        return DW_DLV_OK;
    case DW_AT_string_length_byte_size:
        *s_out = "DW_AT_string_length_byte_size";
        return DW_DLV_OK;
    case DW_AT_rank:
        *s_out = "DW_AT_rank";
        return DW_DLV_OK;
    case DW_AT_str_offsets_base:
        *s_out = "DW_AT_str_offsets_base";
        return DW_DLV_OK;
    case DW_AT_addr_base:
        *s_out = "DW_AT_addr_base";
        return DW_DLV_OK;
    case DW_AT_rnglists_base:
        *s_out = "DW_AT_rnglists_base";
        return DW_DLV_OK;
    case DW_AT_dwo_id:
        *s_out = "DW_AT_dwo_id";
        return DW_DLV_OK;
    case DW_AT_dwo_name:
        *s_out = "DW_AT_dwo_name";
        return DW_DLV_OK;
    case DW_AT_reference:
        *s_out = "DW_AT_reference";
        return DW_DLV_OK;
    case DW_AT_rvalue_reference:
        *s_out = "DW_AT_rvalue_reference";
        return DW_DLV_OK;
    case DW_AT_macros:
        *s_out = "DW_AT_macros";
        return DW_DLV_OK;
    case DW_AT_call_all_calls:
        *s_out = "DW_AT_call_all_calls";
        return DW_DLV_OK;
    case DW_AT_call_all_source_calls:
        *s_out = "DW_AT_call_all_source_calls";
        return DW_DLV_OK;
    case DW_AT_call_all_tail_calls:
        *s_out = "DW_AT_call_all_tail_calls";
        return DW_DLV_OK;
    case DW_AT_call_return_pc:
        *s_out = "DW_AT_call_return_pc";
        return DW_DLV_OK;
    case DW_AT_call_value:
        *s_out = "DW_AT_call_value";
        return DW_DLV_OK;
    case DW_AT_call_origin:
        *s_out = "DW_AT_call_origin";
        return DW_DLV_OK;
    case DW_AT_call_parameter:
        *s_out = "DW_AT_call_parameter";
        return DW_DLV_OK;
    case DW_AT_call_pc:
        *s_out = "DW_AT_call_pc";
        return DW_DLV_OK;
    case DW_AT_call_tail_call:
        *s_out = "DW_AT_call_tail_call";
        return DW_DLV_OK;
    case DW_AT_call_target:
        *s_out = "DW_AT_call_target";
        return DW_DLV_OK;
    case DW_AT_call_target_clobbered:
        *s_out = "DW_AT_call_target_clobbered";
        return DW_DLV_OK;
    case DW_AT_call_data_location:
        *s_out = "DW_AT_call_data_location";
        return DW_DLV_OK;
    case DW_AT_call_data_value:
        *s_out = "DW_AT_call_data_value";
        return DW_DLV_OK;
    case DW_AT_noreturn:
        *s_out = "DW_AT_noreturn";
        return DW_DLV_OK;
    case DW_AT_alignment:
        *s_out = "DW_AT_alignment";
        return DW_DLV_OK;
    case DW_AT_export_symbols:
        *s_out = "DW_AT_export_symbols";
        return DW_DLV_OK;
    case DW_AT_deleted:
        *s_out = "DW_AT_deleted";
        return DW_DLV_OK;
    case DW_AT_defaulted:
        *s_out = "DW_AT_defaulted";
        return DW_DLV_OK;
    case DW_AT_loclists_base:
        *s_out = "DW_AT_loclists_base";
        return DW_DLV_OK;
    case DW_AT_language_name:
        *s_out = "DW_AT_language_name";
        return DW_DLV_OK;
    case DW_AT_language_version:
        *s_out = "DW_AT_language_version";
        return DW_DLV_OK;
    case DW_AT_ghs_namespace_alias:
        *s_out = "DW_AT_ghs_namespace_alias";
        return DW_DLV_OK;
    case DW_AT_ghs_using_namespace:
        *s_out = "DW_AT_ghs_using_namespace";
        return DW_DLV_OK;
    case DW_AT_ghs_using_declaration:
        *s_out = "DW_AT_ghs_using_declaration";
        return DW_DLV_OK;
    case DW_AT_HP_block_index:
        *s_out = "DW_AT_HP_block_index";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2000. DW_AT_lo_user */
    /*  Skipping alternate spelling of value
        0x2000. DW_AT_TI_veneer */
    case DW_AT_MIPS_fde:
        *s_out = "DW_AT_MIPS_fde";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2001. DW_AT_TI_symbol_name */
    /*  Skipping alternate spelling of value
        0x2001. DW_AT_HP_unmodifiable */
    /*  Skipping alternate spelling of value
        0x2001. DW_AT_CPQ_discontig_ranges */
    case DW_AT_MIPS_loop_begin:
        *s_out = "DW_AT_MIPS_loop_begin";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2002. DW_AT_CPQ_semantic_events */
    case DW_AT_MIPS_tail_loop_begin:
        *s_out = "DW_AT_MIPS_tail_loop_begin";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2003. DW_AT_CPQ_split_lifetimes_var */
    case DW_AT_MIPS_epilog_begin:
        *s_out = "DW_AT_MIPS_epilog_begin";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2004. DW_AT_CPQ_split_lifetimes_rtn */
    case DW_AT_MIPS_loop_unroll_factor:
        *s_out = "DW_AT_MIPS_loop_unroll_factor";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2005. DW_AT_HP_prologue */
    /*  Skipping alternate spelling of value
        0x2005. DW_AT_CPQ_prologue_length */
    case DW_AT_MIPS_software_pipeline_depth:
        *s_out = "DW_AT_MIPS_software_pipeline_depth";
        return DW_DLV_OK;
    case DW_AT_MIPS_linkage_name:
        *s_out = "DW_AT_MIPS_linkage_name";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2007. DW_AT_ghs_mangled */
    case DW_AT_MIPS_stride:
        *s_out = "DW_AT_MIPS_stride";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2008. DW_AT_HP_epilogue */
    case DW_AT_MIPS_abstract_name:
        *s_out = "DW_AT_MIPS_abstract_name";
        return DW_DLV_OK;
    case DW_AT_MIPS_clone_origin:
        *s_out = "DW_AT_MIPS_clone_origin";
        return DW_DLV_OK;
    case DW_AT_MIPS_has_inlines:
        *s_out = "DW_AT_MIPS_has_inlines";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x200b. DW_AT_TI_version */
    case DW_AT_MIPS_stride_byte:
        *s_out = "DW_AT_MIPS_stride_byte";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x200c. DW_AT_TI_asm */
    case DW_AT_MIPS_stride_elem:
        *s_out = "DW_AT_MIPS_stride_elem";
        return DW_DLV_OK;
    case DW_AT_MIPS_ptr_dopetype:
        *s_out = "DW_AT_MIPS_ptr_dopetype";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x200e. DW_AT_TI_skeletal */
    case DW_AT_MIPS_allocatable_dopetype:
        *s_out = "DW_AT_MIPS_allocatable_dopetype";
        return DW_DLV_OK;
    case DW_AT_MIPS_assumed_shape_dopetype:
        *s_out = "DW_AT_MIPS_assumed_shape_dopetype";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2010. DW_AT_HP_actuals_stmt_list */
    case DW_AT_MIPS_assumed_size:
        *s_out = "DW_AT_MIPS_assumed_size";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2011. DW_AT_TI_interrupt */
    /*  Skipping alternate spelling of value
        0x2011. DW_AT_HP_proc_per_section */
    case DW_AT_HP_raw_data_ptr:
        *s_out = "DW_AT_HP_raw_data_ptr";
        return DW_DLV_OK;
    case DW_AT_HP_pass_by_reference:
        *s_out = "DW_AT_HP_pass_by_reference";
        return DW_DLV_OK;
    case DW_AT_HP_opt_level:
        *s_out = "DW_AT_HP_opt_level";
        return DW_DLV_OK;
    case DW_AT_HP_prof_version_id:
        *s_out = "DW_AT_HP_prof_version_id";
        return DW_DLV_OK;
    case DW_AT_HP_opt_flags:
        *s_out = "DW_AT_HP_opt_flags";
        return DW_DLV_OK;
    case DW_AT_HP_cold_region_low_pc:
        *s_out = "DW_AT_HP_cold_region_low_pc";
        return DW_DLV_OK;
    case DW_AT_HP_cold_region_high_pc:
        *s_out = "DW_AT_HP_cold_region_high_pc";
        return DW_DLV_OK;
    case DW_AT_HP_all_variables_modifiable:
        *s_out = "DW_AT_HP_all_variables_modifiable";
        return DW_DLV_OK;
    case DW_AT_HP_linkage_name:
        *s_out = "DW_AT_HP_linkage_name";
        return DW_DLV_OK;
    case DW_AT_HP_prof_flags:
        *s_out = "DW_AT_HP_prof_flags";
        return DW_DLV_OK;
    case DW_AT_HP_unit_name:
        *s_out = "DW_AT_HP_unit_name";
        return DW_DLV_OK;
    case DW_AT_HP_unit_size:
        *s_out = "DW_AT_HP_unit_size";
        return DW_DLV_OK;
    case DW_AT_HP_widened_byte_size:
        *s_out = "DW_AT_HP_widened_byte_size";
        return DW_DLV_OK;
    case DW_AT_HP_definition_points:
        *s_out = "DW_AT_HP_definition_points";
        return DW_DLV_OK;
    case DW_AT_HP_default_location:
        *s_out = "DW_AT_HP_default_location";
        return DW_DLV_OK;
    case DW_AT_INTEL_other_endian:
        *s_out = "DW_AT_INTEL_other_endian";
        return DW_DLV_OK;
    case DW_AT_HP_is_result_param:
        *s_out = "DW_AT_HP_is_result_param";
        return DW_DLV_OK;
    case DW_AT_ghs_rsm:
        *s_out = "DW_AT_ghs_rsm";
        return DW_DLV_OK;
    case DW_AT_ghs_frsm:
        *s_out = "DW_AT_ghs_frsm";
        return DW_DLV_OK;
    case DW_AT_ghs_frames:
        *s_out = "DW_AT_ghs_frames";
        return DW_DLV_OK;
    case DW_AT_ghs_rso:
        *s_out = "DW_AT_ghs_rso";
        return DW_DLV_OK;
    case DW_AT_ghs_subcpu:
        *s_out = "DW_AT_ghs_subcpu";
        return DW_DLV_OK;
    case DW_AT_ghs_lbrace_line:
        *s_out = "DW_AT_ghs_lbrace_line";
        return DW_DLV_OK;
    case DW_AT_sf_names:
        *s_out = "DW_AT_sf_names";
        return DW_DLV_OK;
    case DW_AT_src_info:
        *s_out = "DW_AT_src_info";
        return DW_DLV_OK;
    case DW_AT_mac_info:
        *s_out = "DW_AT_mac_info";
        return DW_DLV_OK;
    case DW_AT_src_coords:
        *s_out = "DW_AT_src_coords";
        return DW_DLV_OK;
    case DW_AT_body_begin:
        *s_out = "DW_AT_body_begin";
        return DW_DLV_OK;
    case DW_AT_body_end:
        *s_out = "DW_AT_body_end";
        return DW_DLV_OK;
    case DW_AT_GNU_vector:
        *s_out = "DW_AT_GNU_vector";
        return DW_DLV_OK;
    case DW_AT_GNU_guarded_by:
        *s_out = "DW_AT_GNU_guarded_by";
        return DW_DLV_OK;
    case DW_AT_GNU_pt_guarded_by:
        *s_out = "DW_AT_GNU_pt_guarded_by";
        return DW_DLV_OK;
    case DW_AT_GNU_guarded:
        *s_out = "DW_AT_GNU_guarded";
        return DW_DLV_OK;
    case DW_AT_GNU_pt_guarded:
        *s_out = "DW_AT_GNU_pt_guarded";
        return DW_DLV_OK;
    case DW_AT_GNU_locks_excluded:
        *s_out = "DW_AT_GNU_locks_excluded";
        return DW_DLV_OK;
    case DW_AT_GNU_exclusive_locks_required:
        *s_out = "DW_AT_GNU_exclusive_locks_required";
        return DW_DLV_OK;
    case DW_AT_GNU_shared_locks_required:
        *s_out = "DW_AT_GNU_shared_locks_required";
        return DW_DLV_OK;
    case DW_AT_GNU_odr_signature:
        *s_out = "DW_AT_GNU_odr_signature";
        return DW_DLV_OK;
    case DW_AT_GNU_template_name:
        *s_out = "DW_AT_GNU_template_name";
        return DW_DLV_OK;
    case DW_AT_GNU_call_site_value:
        *s_out = "DW_AT_GNU_call_site_value";
        return DW_DLV_OK;
    case DW_AT_GNU_call_site_data_value:
        *s_out = "DW_AT_GNU_call_site_data_value";
        return DW_DLV_OK;
    case DW_AT_GNU_call_site_target:
        *s_out = "DW_AT_GNU_call_site_target";
        return DW_DLV_OK;
    case DW_AT_GNU_call_site_target_clobbered:
        *s_out = "DW_AT_GNU_call_site_target_clobbered";
        return DW_DLV_OK;
    case DW_AT_GNU_tail_call:
        *s_out = "DW_AT_GNU_tail_call";
        return DW_DLV_OK;
    case DW_AT_GNU_all_tail_call_sites:
        *s_out = "DW_AT_GNU_all_tail_call_sites";
        return DW_DLV_OK;
    case DW_AT_GNU_all_call_sites:
        *s_out = "DW_AT_GNU_all_call_sites";
        return DW_DLV_OK;
    case DW_AT_GNU_all_source_call_sites:
        *s_out = "DW_AT_GNU_all_source_call_sites";
        return DW_DLV_OK;
    case DW_AT_GNU_macros:
        *s_out = "DW_AT_GNU_macros";
        return DW_DLV_OK;
    case DW_AT_GNU_deleted:
        *s_out = "DW_AT_GNU_deleted";
        return DW_DLV_OK;
    case DW_AT_GNU_dwo_name:
        *s_out = "DW_AT_GNU_dwo_name";
        return DW_DLV_OK;
    case DW_AT_GNU_dwo_id:
        *s_out = "DW_AT_GNU_dwo_id";
        return DW_DLV_OK;
    case DW_AT_GNU_ranges_base:
        *s_out = "DW_AT_GNU_ranges_base";
        return DW_DLV_OK;
    case DW_AT_GNU_addr_base:
        *s_out = "DW_AT_GNU_addr_base";
        return DW_DLV_OK;
    case DW_AT_GNU_pubnames:
        *s_out = "DW_AT_GNU_pubnames";
        return DW_DLV_OK;
    case DW_AT_GNU_pubtypes:
        *s_out = "DW_AT_GNU_pubtypes";
        return DW_DLV_OK;
    case DW_AT_GNU_discriminator:
        *s_out = "DW_AT_GNU_discriminator";
        return DW_DLV_OK;
    case DW_AT_GNU_locviews:
        *s_out = "DW_AT_GNU_locviews";
        return DW_DLV_OK;
    case DW_AT_GNU_entry_view:
        *s_out = "DW_AT_GNU_entry_view";
        return DW_DLV_OK;
    case DW_AT_SUN_template:
        *s_out = "DW_AT_SUN_template";
        return DW_DLV_OK;
    /*  Skipping alternate spelling of value
        0x2201. DW_AT_VMS_rtnbeg_pd_address */
    case DW_AT_SUN_alignment:
        *s_out = "DW_AT_SUN_alignment";
        return DW_DLV_OK;
    case DW_AT_SUN_vtable:
        *s_out = "DW_AT_SUN_vtable";
        return DW_DLV_OK;
    case DW_AT_SUN_count_guarantee:
        *s_out = "DW_AT_SUN_count_guarantee";
        return DW_DLV_OK;
    case DW_AT_SUN_command_line:
        *s_out = "DW_AT_SUN_command_line";
        return DW_DLV_OK;
    case DW_AT_SUN_vbase:
        *s_out = "DW_AT_SUN_vbase";
        return DW_DLV_OK;
    case DW_AT_SUN_compile_options:
        *s_out = "DW_AT_SUN_compile_options";
        return DW_DLV_OK;
    case DW_AT_SUN_language:
        *s_out = "DW_AT_SUN_language";
        return DW_DLV_OK;
    case DW_AT_SUN_browser_file:
        *s_out = "DW_AT_SUN_browser_file";
        return DW_DLV_OK;
    case DW_AT_SUN_vtable_abi:
        *s_out = "DW_AT_SUN_vtable_abi";
        return DW_DLV_OK;
    case DW_AT_SUN_func_offsets:
        *s_out = "DW_AT_SUN_func_offsets";
        return DW_DLV_OK;
    case DW_AT_SUN_cf_kind:
        *s_out = "DW_AT_SUN_cf_kind";
        return DW_DLV_OK;
    case DW_AT_SUN_vtable_index:
        *s_out = "DW_AT_SUN_vtable_index";
        return DW_DLV_OK;
    case DW_AT_SUN_omp_tpriv_addr:
        *s_out = "DW_AT_SUN_omp_tpriv_addr";
        return DW_DLV_OK;
    case DW_AT_SUN_omp_child_func:
        *s_out = "DW_AT_SUN_omp_child_func";
        return DW_DLV_OK;
    case DW_AT_SUN_func_offset:
        *s_out = "DW_AT_SUN_func_offset";
        return DW_DLV_OK;
    case DW_AT_SUN_memop_type_ref:
        *s_out = "DW_AT_SUN_memop_type_ref";
        return DW_DLV_OK;
    case DW_AT_SUN_profile_id:
        *s_out = "DW_AT_SUN_profile_id";
        return DW_DLV_OK;
    case DW_AT_SUN_memop_signature:
        *s_out = "DW_AT_SUN_memop_signature";
        return DW_DLV_OK;
    case DW_AT_SUN_obj_dir:
        *s_out = "DW_AT_SUN_obj_dir";
        return DW_DLV_OK;
    case DW_AT_SUN_obj_file:
        *s_out = "DW_AT_SUN_obj_file";
        return DW_DLV_OK;
    case DW_AT_SUN_original_name:
        *s_out = "DW_AT_SUN_original_name";
        return DW_DLV_OK;
    case DW_AT_SUN_hwcprof_signature:
        *s_out = "DW_AT_SUN_hwcprof_signature";
        return DW_DLV_OK;
    case DW_AT_SUN_amd64_parmdump:
        *s_out = "DW_AT_SUN_amd64_parmdump";
        return DW_DLV_OK;
    case DW_AT_SUN_part_link_name:
        *s_out = "DW_AT_SUN_part_link_name";
        return DW_DLV_OK;
    case DW_AT_SUN_link_name:
        *s_out = "DW_AT_SUN_link_name";
        return DW_DLV_OK;
    case DW_AT_SUN_pass_with_const:
        *s_out = "DW_AT_SUN_pass_with_const";
        return DW_DLV_OK;
    case DW_AT_SUN_return_with_const:
        *s_out = "DW_AT_SUN_return_with_const";
        return DW_DLV_OK;
    case DW_AT_SUN_import_by_name:
        *s_out = "DW_AT_SUN_import_by_name";
        return DW_DLV_OK;
    case DW_AT_SUN_f90_pointer:
        *s_out = "DW_AT_SUN_f90_pointer";
        return DW_DLV_OK;
    case DW_AT_SUN_pass_by_ref:
        *s_out = "DW_AT_SUN_pass_by_ref";
        return DW_DLV_OK;
    case DW_AT_SUN_f90_allocatable:
        *s_out = "DW_AT_SUN_f90_allocatable";
        return DW_DLV_OK;
    case DW_AT_SUN_f90_assumed_shape_array:
        *s_out = "DW_AT_SUN_f90_assumed_shape_array";
        return DW_DLV_OK;
    case DW_AT_SUN_c_vla:
        *s_out = "DW_AT_SUN_c_vla";
        return DW_DLV_OK;
    case DW_AT_SUN_return_value_ptr:
        *s_out = "DW_AT_SUN_return_value_ptr";
        return DW_DLV_OK;
    case DW_AT_SUN_dtor_start:
        *s_out = "DW_AT_SUN_dtor_start";
        return DW_DLV_OK;
    case DW_AT_SUN_dtor_length:
        *s_out = "DW_AT_SUN_dtor_length";
        return DW_DLV_OK;
    case DW_AT_SUN_dtor_state_initial:
        *s_out = "DW_AT_SUN_dtor_state_initial";
        return DW_DLV_OK;
    case DW_AT_SUN_dtor_state_final:
        *s_out = "DW_AT_SUN_dtor_state_final";
        return DW_DLV_OK;
    case DW_AT_SUN_dtor_state_deltas:
        *s_out = "DW_AT_SUN_dtor_state_deltas";
        return DW_DLV_OK;
    case DW_AT_SUN_import_by_lname:
        *s_out = "DW_AT_SUN_import_by_lname";
        return DW_DLV_OK;
    case DW_AT_SUN_f90_use_only:
        *s_out = "DW_AT_SUN_f90_use_only";
        return DW_DLV_OK;
    case DW_AT_SUN_namelist_spec:
        *s_out = "DW_AT_SUN_namelist_spec";
        return DW_DLV_OK;
    case DW_AT_SUN_is_omp_child_func:
        *s_out = "DW_AT_SUN_is_omp_child_func";
        return DW_DLV_OK;
    case DW_AT_SUN_fortran_main_alias:
        *s_out = "DW_AT_SUN_fortran_main_alias";
        return DW_DLV_OK;
    case DW_AT_SUN_fortran_based:
        *s_out = "DW_AT_SUN_fortran_based";
        return DW_DLV_OK;
    case DW_AT_ALTIUM_loclist:
        *s_out = "DW_AT_ALTIUM_loclist";
        return DW_DLV_OK;
    case DW_AT_use_GNAT_descriptive_type:
        *s_out = "DW_AT_use_GNAT_descriptive_type";
        return DW_DLV_OK;
    case DW_AT_GNAT_descriptive_type:
        *s_out = "DW_AT_GNAT_descriptive_type";
        return DW_DLV_OK;
    case DW_AT_GNU_numerator:
        *s_out = "DW_AT_GNU_numerator";
        return DW_DLV_OK;
    case DW_AT_GNU_denominator:
        *s_out = "DW_AT_GNU_denominator";
        return DW_DLV_OK;
    case DW_AT_GNU_bias:
        *s_out = "DW_AT_GNU_bias";
        return DW_DLV_OK;
    case DW_AT_go_kind:
        *s_out = "DW_AT_go_kind";
        return DW_DLV_OK;
    case DW_AT_go_key:
        *s_out = "DW_AT_go_key";
        return DW_DLV_OK;
    case DW_AT_go_elem:
        *s_out = "DW_AT_go_elem";
        return DW_DLV_OK;
    case DW_AT_go_embedded_field:
        *s_out = "DW_AT_go_embedded_field";
        return DW_DLV_OK;
    case DW_AT_go_runtime_type:
        *s_out = "DW_AT_go_runtime_type";
        return DW_DLV_OK;
    case DW_AT_go_package_name:
        *s_out = "DW_AT_go_package_name";
        return DW_DLV_OK;
    case DW_AT_go_dict_index:
        *s_out = "DW_AT_go_dict_index";
        return DW_DLV_OK;
    case DW_AT_go_closure_offset:
        *s_out = "DW_AT_go_closure_offset";
        return DW_DLV_OK;
    case DW_AT_upc_threads_scaled:
        *s_out = "DW_AT_upc_threads_scaled";
        return DW_DLV_OK;
    case DW_AT_IBM_wsa_addr:
        *s_out = "DW_AT_IBM_wsa_addr";
        return DW_DLV_OK;
    case DW_AT_IBM_home_location:
        *s_out = "DW_AT_IBM_home_location";
        return DW_DLV_OK;
    case DW_AT_IBM_alt_srcview:
        *s_out = "DW_AT_IBM_alt_srcview";
        return DW_DLV_OK;
    case DW_AT_PGI_lbase:
        *s_out = "DW_AT_PGI_lbase";
        return DW_DLV_OK;
    case DW_AT_PGI_soffset:
        *s_out = "DW_AT_PGI_soffset";
        return DW_DLV_OK;
    case DW_AT_PGI_lstride:
        *s_out = "DW_AT_PGI_lstride";
        return DW_DLV_OK;
    case DW_AT_BORLAND_property_read:
        *s_out = "DW_AT_BORLAND_property_read";
        return DW_DLV_OK;
    case DW_AT_BORLAND_property_write:
        *s_out = "DW_AT_BORLAND_property_write";
        return DW_DLV_OK;
    case DW_AT_BORLAND_property_implements:
        *s_out = "DW_AT_BORLAND_property_implements";
        return DW_DLV_OK;
    case DW_AT_BORLAND_property_index:
        *s_out = "DW_AT_BORLAND_property_index";
        return DW_DLV_OK;
    case DW_AT_BORLAND_property_default:
        *s_out = "DW_AT_BORLAND_property_default";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_unit:
        *s_out = "DW_AT_BORLAND_Delphi_unit";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_class:
        *s_out = "DW_AT_BORLAND_Delphi_class";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_record:
        *s_out = "DW_AT_BORLAND_Delphi_record";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_metaclass:
        *s_out = "DW_AT_BORLAND_Delphi_metaclass";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_constructor:
        *s_out = "DW_AT_BORLAND_Delphi_constructor";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_destructor:
        *s_out = "DW_AT_BORLAND_Delphi_destructor";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_anonymous_method:
        *s_out = "DW_AT_BORLAND_Delphi_anonymous_method";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_interface:
        *s_out = "DW_AT_BORLAND_Delphi_interface";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_ABI:
        *s_out = "DW_AT_BORLAND_Delphi_ABI";
        return DW_DLV_OK;
    case DW_AT_BORLAND_Delphi_frameptr:
        *s_out = "DW_AT_BORLAND_Delphi_frameptr";
        return DW_DLV_OK;
    case DW_AT_BORLAND_closure:
        *s_out = "DW_AT_BORLAND_closure";
        return DW_DLV_OK;
    case DW_AT_LLVM_include_path:
        *s_out = "DW_AT_LLVM_include_path";
        return DW_DLV_OK;
    case DW_AT_LLVM_config_macros:
        *s_out = "DW_AT_LLVM_config_macros";
        return DW_DLV_OK;
    case DW_AT_LLVM_sysroot:
        *s_out = "DW_AT_LLVM_sysroot";
        return DW_DLV_OK;
    case DW_AT_LLVM_tag_offset:
        *s_out = "DW_AT_LLVM_tag_offset";
        return DW_DLV_OK;
    case DW_AT_LLVM_apinotes:
        *s_out = "DW_AT_LLVM_apinotes";
        return DW_DLV_OK;
    case DW_AT_LLVM_active_lane:
        *s_out = "DW_AT_LLVM_active_lane";
        return DW_DLV_OK;
    case DW_AT_LLVM_augmentation:
        *s_out = "DW_AT_LLVM_augmentation";
        return DW_DLV_OK;
    case DW_AT_LLVM_lanes:
        *s_out = "DW_AT_LLVM_lanes";
        return DW_DLV_OK;
    case DW_AT_LLVM_lane_pc:
        *s_out = "DW_AT_LLVM_lane_pc";
        return DW_DLV_OK;
    case DW_AT_LLVM_vector_size:
        *s_out = "DW_AT_LLVM_vector_size";
        return DW_DLV_OK;
    case DW_AT_APPLE_optimized:
        *s_out = "DW_AT_APPLE_optimized";
        return DW_DLV_OK;
    case DW_AT_APPLE_flags:
        *s_out = "DW_AT_APPLE_flags";
        return DW_DLV_OK;
    case DW_AT_APPLE_isa:
        *s_out = "DW_AT_APPLE_isa";
        return DW_DLV_OK;
    case DW_AT_APPLE_block:
        *s_out = "DW_AT_APPLE_block";
        return DW_DLV_OK;
    case DW_AT_APPLE_major_runtime_vers:
        *s_out = "DW_AT_APPLE_major_runtime_vers";
        return DW_DLV_OK;
    case DW_AT_APPLE_runtime_class:
        *s_out = "DW_AT_APPLE_runtime_class";
        return DW_DLV_OK;
    case DW_AT_APPLE_omit_frame_ptr:
        *s_out = "DW_AT_APPLE_omit_frame_ptr";
        return DW_DLV_OK;
    case DW_AT_APPLE_property_name:
        *s_out = "DW_AT_APPLE_property_name";
        return DW_DLV_OK;
    case DW_AT_APPLE_property_getter:
        *s_out = "DW_AT_APPLE_property_getter";
        return DW_DLV_OK;
    case DW_AT_APPLE_property_setter:
        *s_out = "DW_AT_APPLE_property_setter";
        return DW_DLV_OK;
    case DW_AT_APPLE_property_attribute:
        *s_out = "DW_AT_APPLE_property_attribute";
        return DW_DLV_OK;
    case DW_AT_APPLE_objc_complete_type:
        *s_out = "DW_AT_APPLE_objc_complete_type";
        return DW_DLV_OK;
    case DW_AT_APPLE_property:
        *s_out = "DW_AT_APPLE_property";
        return DW_DLV_OK;
    case DW_AT_APPLE_objc_direct:
        *s_out = "DW_AT_APPLE_objc_direct";
        return DW_DLV_OK;
    case DW_AT_APPLE_sdk:
        *s_out = "DW_AT_APPLE_sdk";
        return DW_DLV_OK;
    case DW_AT_APPLE_origin:
        *s_out = "DW_AT_APPLE_origin";
        return DW_DLV_OK;
    case DW_AT_hi_user:
        *s_out = "DW_AT_hi_user";
        return DW_DLV_OK;
    default: break;
    }
    return DW_DLV_NO_ENTRY;
}
/* ARGSUSED */
int
dwarf_get_LNCT_name (unsigned int val,
    const char ** s_out)
{
    switch (val) {
    case DW_LNCT_path:
        *s_out = "DW_LNCT_path";
        return DW_DLV_OK;
    case DW_LNCT_directory_index:
        *s_out = "DW_LNCT_directory_index";
        return DW_DLV_OK;
    case DW_LNCT_timestamp:
        *s_out = "DW_LNCT_timestamp";
        return DW_DLV_OK;
    case DW_LNCT_size:
        *s_out = "DW_LNCT_size";
        return DW_DLV_OK;
    case DW_LNCT_MD5:
        *s_out = "DW_LNCT_MD5";
        return DW_DLV_OK;
    case DW_LNCT_GNU_subprogram_name:
        *s_out = "DW_LNCT_GNU_subprogram_name";
        return DW_DLV_OK;
    case DW_LNCT_GNU_decl_file:
        *s_out = "DW_LNCT_GNU_decl_file";
        return DW_DLV_OK;
    case DW_LNCT_GNU_decl_line:
        *s_out = "DW_LNCT_GNU_decl_line";
        return DW_DLV_OK;
    case DW_LNCT_lo_user:
        *s_out = "DW_LNCT_lo_user";
        return DW_DLV_OK;
    case DW_LNCT_LLVM_source:
        *s_out = "DW_LNCT_LLVM_source";
        return DW_DLV_OK;
    case DW_LNCT_LLVM_is_MD5:
        *s_out = "DW_LNCT_LLVM_is_MD5";
        return DW_DLV_OK;
    case DW_LNCT_hi_user:
        *s_out = "DW_LNCT_hi_user";
        return DW_DLV_OK;
    default: break;
    }
    return DW_DLV_NO_ENTRY;
}

/* END FILE */
