/**
 * Defines tests for validating CPAD-JSON IR output from the cpad-parse library.
 *
 * Author: drewwalton@microsoft.com
 **/

#include "test-utils.h"
#include "string.h"
#include "assert.h"
#include <ctype.h>
#include <json.h>
#include <libcper/log.h>
#include <libcper/cper-utils.h>

#include <libcper/Cpad.h>
#include <libcper/cpad-parse.h>
#include <libcper/cpad-print.h>
#include <libcper/cper-parse.h>
#include <libcper/platform-action-cper.h>
#include <libcper/generator/cpad-generate.h>
#include <libcper/generator/sections/gen-cpad-section.h>
#include <libcper/sections/cpad-section.h>

// Set to 1 to (re)generate the committed CPAD example files, then set back to 0.
static const int GEN_CPAD_EXAMPLES = 0;

//Returns a ready-for-use memory stream containing a CPAD record with the given sections inside.
static FILE *generate_cpad_record_memstream(const char **types,
					    UINT16 *action_ids,
					    UINT16 num_types, char **buf,
					    size_t *buf_size,
					    int single_section)
{
	FILE *stream = open_memstream(buf, buf_size);
	if (!single_section) {
		generate_cpad_record((char **)(types), action_ids, num_types,
				     stream);
	} else {
		generate_single_cpad_section_record(
			(char *)(types[0]), action_ids ? action_ids[0] : 0,
			stream);
	}
	fclose(stream);
	return fmemopen(*buf, *buf_size, "r");
}

static const char *cpad_ext = "cpadhex";
static const char *json_ext = "json";

/*
 * Example (golden) file helpers.
 */
struct cpad_file_info {
	char *cpad_out;
	char *json_out;
};

static void free_cpad_file_info(struct cpad_file_info *info)
{
	if (info == NULL) {
		return;
	}
	free(info->cpad_out);
	free(info->json_out);
	free(info);
}

static struct cpad_file_info *cpad_file_info_init(const char *example_name)
{
	struct cpad_file_info *info = (struct cpad_file_info *)calloc(
		1, sizeof(struct cpad_file_info));
	if (info == NULL) {
		return NULL;
	}

	size_t size = strlen(LIBCPER_EXAMPLES) + 1 + strlen(example_name) + 1 +
		      strlen(cpad_ext) + 1;
	info->cpad_out = (char *)malloc(size);
	if (snprintf(info->cpad_out, size, "%s/%s.%s", LIBCPER_EXAMPLES,
		     example_name, cpad_ext) != (int)size - 1) {
		free_cpad_file_info(info);
		return NULL;
	}

	size = strlen(LIBCPER_EXAMPLES) + 1 + strlen(example_name) + 1 +
	       strlen(json_ext) + 1;
	info->json_out = (char *)malloc(size);
	if (snprintf(info->json_out, size, "%s/%s.%s", LIBCPER_EXAMPLES,
		     example_name, json_ext) != (int)size - 1) {
		free_cpad_file_info(info);
		return NULL;
	}
	return info;
}

static int hex2int(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

//Converts a hex text buffer (newlines ignored) into binary. Returns byte count.
static int string_to_binary(const char *source, size_t length,
			    unsigned char **retval)
{
	*retval = malloc(length);
	if (*retval == NULL) {
		return -1;
	}
	int uppernibble = 1;
	size_t ret_index = 0;
	for (size_t i = 0; i < length; i++) {
		char c = source[i];
		if (c == '\n') {
			continue;
		}
		int val = hex2int(c);
		if (val < 0) {
			printf("Invalid hex character in test file: %c at offset %zu\n",
			       c, i);
			return -1;
		}
		if (uppernibble) {
			(*retval)[ret_index] = (unsigned char)(val << 4);
		} else {
			(*retval)[ret_index] += (unsigned char)val;
			ret_index++;
		}
		uppernibble = !uppernibble;
	}
	return ret_index;
}

//Generates the committed example pair (binary hex + JSON) for the given CPAD type.
static void cpad_create_examples(const char *example_name, const char *type,
				 UINT16 action_id)
{
	struct cpad_file_info *info = cpad_file_info_init(example_name);
	assert(info != NULL);

	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(&type, &action_id, 1,
						      &buf, &size, 0);
	assert(record != NULL);

	//Write example CPAD to disk as hex (15 bytes per line).
	FILE *out = fopen(info->cpad_out, "wb");
	assert(out != NULL);
	for (size_t i = 0; i < size; i++) {
		fprintf(out, "%02x", (unsigned char)buf[i]);
		if (i % 15 == 14) {
			fwrite("\n", 1, 1, out);
		}
	}
	fclose(out);

	//Convert to IR and write JSON output.
	rewind(record);
	json_object *ir = cpad_to_ir(record);
	assert(ir != NULL);
	json_object_to_file_ext(info->json_out, ir, JSON_C_TO_STRING_PRETTY);

	json_object_put(ir);
	fclose(record);
	free(buf);
	free_cpad_file_info(info);
}

//Parses a committed example .cpadhex and asserts equality with its .json.
static void cpad_example_section_ir_test(const char *example_name)
{
	struct cpad_file_info *info = cpad_file_info_init(example_name);
	assert(info != NULL);

	FILE *cpad_file = fopen(info->cpad_out, "rb");
	assert(cpad_file != NULL);
	fseek(cpad_file, 0, SEEK_END);
	size_t length = ftell(cpad_file);
	fseek(cpad_file, 0, SEEK_SET);
	char *buffer = (char *)malloc(length);
	assert(buffer != NULL);
	assert(fread(buffer, 1, length, cpad_file) == length);
	fclose(cpad_file);

	unsigned char *cpad_bin = NULL;
	int cpad_bin_len = string_to_binary(buffer, length, &cpad_bin);
	assert(cpad_bin_len > 0);

	json_object *ir = cpad_buf_to_ir(cpad_bin, cpad_bin_len);
	assert(ir != NULL);

	json_object *expected = json_object_from_file(info->json_out);
	assert(expected != NULL);

	if (!json_object_equal(ir, expected)) {
		cper_print_log(
			"CPAD example mismatch for %s\nir: %s\nexpected: %s\n",
			example_name,
			json_object_to_json_string_ext(ir,
						       JSON_C_TO_STRING_PRETTY),
			json_object_to_json_string_ext(
				expected, JSON_C_TO_STRING_PRETTY));
		assert(0);
	}

	json_object_put(ir);
	json_object_put(expected);
	free(buffer);
	free(cpad_bin);
	free_cpad_file_info(info);
}

/*
 * IR-validity tests.
 */
static void cpad_log_section_ir_test(const char *type, UINT16 action_id,
				     int single_section)
{
	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(
		&type, &action_id, 1, &buf, &size, single_section);
	assert(record != NULL);

	json_object *ir = single_section ? cpad_single_section_to_ir(record) :
					   cpad_to_ir(record);
	fclose(record);
	free(buf);
	assert(ir != NULL);

	int valid = schema_validate_cpad_from_file(ir, single_section,
						   /*all_valid_bits*/ 1);
	json_object_put(ir);
	if (valid < 0) {
		printf("CPAD IR validation failed (single section mode = %d)\n",
		       single_section);
		assert(0);
	}
}

static void cpad_buf_log_section_ir_test(const char *type, UINT16 action_id,
					 int single_section)
{
	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(
		&type, &action_id, 1, &buf, &size, single_section);
	assert(record != NULL);

	json_object *ir =
		single_section ?
			cpad_buf_single_section_to_ir((UINT8 *)buf, size) :
			cpad_buf_to_ir((UINT8 *)buf, size);
	fclose(record);
	free(buf);
	assert(ir != NULL);

	int valid = schema_validate_cpad_from_file(ir, single_section,
						   /*all_valid_bits*/ 1);
	json_object_put(ir);
	if (valid < 0) {
		printf("CPAD buffer IR validation failed (single section mode = %d)\n",
		       single_section);
		assert(0);
	}
}

/*
 * Binary round-trip test.
 */
static void cpad_log_section_binary_test(const char *type, UINT16 action_id,
					 int single_section)
{
	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(
		&type, &action_id, 1, &buf, &size, single_section);
	assert(record != NULL);

	json_object *ir = single_section ? cpad_single_section_to_ir(record) :
					   cpad_to_ir(record);
	assert(ir != NULL);

	char *cpad_buf = NULL;
	size_t cpad_buf_size = 0;
	FILE *stream = open_memstream(&cpad_buf, &cpad_buf_size);
	if (single_section) {
		ir_single_section_to_cpad(ir, stream);
	} else {
		ir_to_cpad(ir, stream);
	}
	fclose(stream);

	assert(size == cpad_buf_size);
	assert(memcmp(buf, cpad_buf, size) == 0);

	fclose(record);
	free(buf);
	free(cpad_buf);
	json_object_put(ir);
}

static void cpad_log_section_dual_ir_test(const char *type, UINT16 action_id)
{
	cpad_log_section_ir_test(type, action_id, 0);
	cpad_log_section_ir_test(type, action_id, 1);
	cpad_buf_log_section_ir_test(type, action_id, 0);
	cpad_buf_log_section_ir_test(type, action_id, 1);
}

static void cpad_log_section_dual_binary_test(const char *type,
					      UINT16 action_id)
{
	cpad_log_section_binary_test(type, action_id, 0);
	cpad_log_section_binary_test(type, action_id, 1);
}

/*
 * Per-section tests.
 */
static void OsGenericCpadTests_IRValid(void)
{
	cpad_log_section_dual_ir_test("os-generic", CPAD_ACTION_REPLACE_PART);
	//Also exercise a proprietary action id.
	cpad_log_section_dual_ir_test("os-generic",
				      FIRST_PROPRIETARY_ACTION_ID);
}
static void OsGenericCpadTests_BinaryEqual(void)
{
	cpad_log_section_dual_binary_test("os-generic",
					  CPAD_ACTION_REPLACE_PART);
	cpad_log_section_dual_binary_test("os-generic",
					  FIRST_PROPRIETARY_ACTION_ID);
}

static void UnknownCpadTests_IRValid(void)
{
	cpad_log_section_dual_ir_test("unknown", CPAD_ACTION_DO_NOTHING);
}
static void UnknownCpadTests_BinaryEqual(void)
{
	cpad_log_section_dual_binary_test("unknown", CPAD_ACTION_DO_NOTHING);
}

//Full record with multiple sections.
static void MultiSectionCpadTests(void)
{
	const char *types[2] = { "os-generic", "os-generic" };
	UINT16 action_ids[2] = { CPAD_ACTION_REPLACE_PART,
				 CPAD_ACTION_POWER_CYCLE };
	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(types, action_ids, 2,
						      &buf, &size, 0);
	assert(record != NULL);

	json_object *ir = cpad_to_ir(record);
	assert(ir != NULL);
	assert(schema_validate_cpad_from_file(ir, 0, 1) >= 0);

	//Binary round-trip.
	char *cpad_buf = NULL;
	size_t cpad_buf_size = 0;
	FILE *stream = open_memstream(&cpad_buf, &cpad_buf_size);
	ir_to_cpad(ir, stream);
	fclose(stream);
	assert(size == cpad_buf_size);
	assert(memcmp(buf, cpad_buf, size) == 0);

	fclose(record);
	free(buf);
	free(cpad_buf);
	json_object_put(ir);
}

/*
 * Header validation tests (no CPER analog).
 */
static void CpadHeaderValidationTests(void)
{
	const char *type = "os-generic";
	UINT16 action_id = CPAD_ACTION_REPLACE_PART;
	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(&type, &action_id, 1,
						      &buf, &size, 0);
	assert(record != NULL);
	fclose(record);
	assert(size >= sizeof(CPAD_HEADER));

	//A freshly generated header must be valid.
	assert(cpad_header_valid(buf, size) == 1);

	//Buffer smaller than the header is invalid.
	assert(cpad_header_valid(buf, sizeof(CPAD_HEADER) - 1) == 0);

	//Corrupt the start signature (offset 0, 4 bytes).
	{
		char *bad = malloc(size);
		memcpy(bad, buf, size);
		bad[0] ^= 0xFF;
		assert(cpad_header_valid(bad, size) == 0);
		free(bad);
	}

	//Corrupt the end signature (offset 6, 4 bytes).
	{
		char *bad = malloc(size);
		memcpy(bad, buf, size);
		bad[6] ^= 0xFF;
		assert(cpad_header_valid(bad, size) == 0);
		free(bad);
	}

	//Zero the section count (offset 10, 2 bytes).
	{
		char *bad = malloc(size);
		memcpy(bad, buf, size);
		bad[10] = 0;
		bad[11] = 0;
		assert(cpad_header_valid(bad, size) == 0);
		free(bad);
	}

	free(buf);
}

/*
 * Action ID -> name rendering tests.
 */
static void CpadActionIdStringTests(void)
{
	assert(strcmp(action_to_string(CPAD_ACTION_DO_NOTHING), "Do Nothing") ==
	       0);
	assert(strcmp(action_to_string(CPAD_ACTION_REPLACE_PART),
		      "Replace Part") == 0);
	//Inject error is a defined action, not "Unknown".
	assert(strcmp(action_to_string(CPAD_ACTION_INJECT_ERROR),
		      "Inject Error") == 0);
	//Proprietary range.
	assert(strcmp(action_to_string(FIRST_PROPRIETARY_ACTION_ID),
		      "Proprietary Action") == 0);
	assert(strcmp(action_to_string(0xFFFF), "Proprietary Action") == 0);
	//Reserved/undefined standard action id (0x000D - 0x7FFF).
	assert(strcmp(action_to_string(0x000D), "Unknown") == 0);
	assert(strcmp(action_to_string(0x7FFF), "Unknown") == 0);
}

/*
 * Platform Action Event return/reason code tests (context-aware).
 */
static void PlatformActionCodeTests(void)
{
	//Return code names.
	assert(strcmp(platform_action_return_code_to_string(
			      EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS),
		      "Success") == 0);
	assert(strcmp(platform_action_return_code_to_string(
			      EFI_PLATFORM_ACTION_RETURN_CODE_POLICY_REJECTED),
		      "Policy Rejected") == 0);
	assert(strcmp(platform_action_return_code_to_string(0x04),
		      "Reserved") == 0);
	assert(strcmp(platform_action_return_code_to_string(0x90),
		      "Vendor-Specific") == 0);

	const UINT8 return_codes[] = {
		EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS,
		EFI_PLATFORM_ACTION_RETURN_CODE_FAILED,
		EFI_PLATFORM_ACTION_RETURN_CODE_PENDING,
		EFI_PLATFORM_ACTION_RETURN_CODE_POLICY_REJECTED,
		0x07 //reserved return code
	};

	for (size_t i = 0; i < sizeof(return_codes) / sizeof(return_codes[0]);
	     i++) {
		UINT8 rc = return_codes[i];
		//NONE and vendor codes are valid for every return code.
		assert(platform_action_reason_code_valid(
			rc, EFI_PLATFORM_ACTION_REASON_CODE_NONE));
		assert(platform_action_reason_code_valid(rc, 0x90));
		assert(platform_action_reason_code_valid(rc, 0xFF));
		//A clearly out-of-range standard reason is invalid everywhere.
		assert(!platform_action_reason_code_valid(rc, 0x40));
	}

	//The 0x01-0x0B reason codes are valid only under Failed.
	assert(platform_action_reason_code_valid(
		EFI_PLATFORM_ACTION_RETURN_CODE_FAILED,
		EFI_PLATFORM_ACTION_REASON_CODE_INVALID_FRUID));
	assert(!platform_action_reason_code_valid(
		EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS,
		EFI_PLATFORM_ACTION_REASON_CODE_INVALID_FRUID));
	assert(!platform_action_reason_code_valid(
		EFI_PLATFORM_ACTION_RETURN_CODE_PENDING,
		EFI_PLATFORM_ACTION_REASON_CODE_TIMEOUT));

	//Reason code names are context-aware.
	assert(strcmp(platform_action_reason_code_to_string(
			      EFI_PLATFORM_ACTION_RETURN_CODE_FAILED,
			      EFI_PLATFORM_ACTION_REASON_CODE_TIMEOUT),
		      "Timeout") == 0);
	assert(strcmp(platform_action_reason_code_to_string(
			      EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS,
			      EFI_PLATFORM_ACTION_REASON_CODE_NONE),
		      "No Reason Code") == 0);
	assert(strcmp(platform_action_reason_code_to_string(
			      EFI_PLATFORM_ACTION_RETURN_CODE_FAILED, 0x90),
		      "Vendor-Specific") == 0);
	//A failed-only reason under a non-failed return code is invalid text.
	assert(strcmp(platform_action_reason_code_to_string(
			      EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS,
			      EFI_PLATFORM_ACTION_REASON_CODE_TIMEOUT),
		      "Reserved/Invalid for this return code") == 0);
}

/*
 * Compile-time-style assertions over the section/generator tables.
 */
static void CpadCompileTimeAssertions_TwoWayConversion(void)
{
	for (size_t i = 0; i < cpad_section_definitions_len; i++) {
		if (cpad_section_definitions[i].ToCPAD != NULL) {
			assert(cpad_section_definitions[i].ToIR != NULL);
		}
		if (cpad_section_definitions[i].ToIR != NULL) {
			assert(cpad_section_definitions[i].ToCPAD != NULL);
		}
	}
}

static void CpadCompileTimeAssertions_ShortcodeNoSpaces(void)
{
	for (size_t i = 0; i < cpad_generator_definitions_len; i++) {
		for (int j = 0;
		     cpad_generator_definitions[i].ShortName[j + 1] != '\0';
		     j++) {
			assert(isspace(cpad_generator_definitions[i]
					       .ShortName[j]) == 0);
		}
	}
}

/*
 * Human-readable record printing (lscpad) tests.
 */
static void CpadPrintRecordTests(void)
{
	const char *type = "os-generic";
	UINT16 action_id = CPAD_ACTION_REPLACE_PART;
	char *buf = NULL;
	size_t size = 0;
	FILE *record = generate_cpad_record_memstream(&type, &action_id, 1,
						      &buf, &size, 0);
	assert(record != NULL);
	fclose(record);

	//With every validation bit set (as the generator does), the formatted
	//output contains the headings/fields and no "not set" markers.
	char *out = NULL;
	size_t out_size = 0;
	FILE *mem = open_memstream(&out, &out_size);
	assert(cpad_print_record("test.cpad", (const unsigned char *)buf, size,
				 mem) == 0);
	fclose(mem);

	assert(strstr(out, "==> test.cpad <==") != NULL);
	assert(strstr(out, "CPAD Header") != NULL);
	assert(strstr(out, "CPAD Section Descriptor [0]") != NULL);
	assert(strstr(out, "Action ID:") != NULL);
	assert(strstr(out, "Replace Part") != NULL);
	assert(strstr(out, "-- Valid Flag Not Set --") == NULL);
	free(out);

	//Clearing a header bit (PlatformID) and a section bit (Confidence)
	//yields the not-set marker.
	CPAD_HEADER *header = (CPAD_HEADER *)buf;
	header->ValidationBits &= ~(1u << CPAD_HEADER_PLATFORM_ID_VALID);
	CPAD_SECTION_DESCRIPTOR *descriptor =
		(CPAD_SECTION_DESCRIPTOR *)(buf + sizeof(CPAD_HEADER));
	descriptor->SecValidMask &= ~(1u << CPAD_SECTION_CONFIDENCE_VALID);

	out = NULL;
	out_size = 0;
	mem = open_memstream(&out, &out_size);
	assert(cpad_print_record("test.cpad", (const unsigned char *)buf, size,
				 mem) == 0);
	fclose(mem);
	assert(strstr(out, "-- Valid Flag Not Set --") != NULL);
	free(out);

	free(buf);
}

/*
 * Platform Action Event CPER creation tests.
 */
static const char *pae_section_string(json_object *ir, int section_index,
				      const char *field)
{
	json_object *sections = json_object_object_get(ir, "sections");
	json_object *section =
		json_object_array_get_idx(sections, section_index);
	json_object *pae =
		json_object_object_get(section, "PlatformActionEvent");
	return json_object_get_string(json_object_object_get(pae, field));
}

static int pae_section_int(json_object *ir, int section_index,
			   const char *field)
{
	json_object *sections = json_object_object_get(ir, "sections");
	json_object *section =
		json_object_array_get_idx(sections, section_index);
	json_object *pae =
		json_object_object_get(section, "PlatformActionEvent");
	return json_object_get_int(json_object_object_get(pae, field));
}

static void CreatePlatformActionCperTests(void)
{
	//Build a three-section CPAD with distinct action ids.
	const char *types[3] = { "os-generic", "os-generic", "unknown" };
	UINT16 action_ids[3] = { CPAD_ACTION_REPLACE_PART,
				 CPAD_ACTION_POWER_CYCLE,
				 FIRST_PROPRIETARY_ACTION_ID + 1 };
	char *cpad_buf = NULL;
	size_t cpad_size = 0;
	FILE *record = generate_cpad_record_memstream(types, action_ids, 3,
						      &cpad_buf, &cpad_size, 0);
	assert(record != NULL);
	fclose(record);

	//Request a subset (sections 0 and 2) with distinct per-section codes.
	PLATFORM_ACTION_EVENT_REQUEST requests[2] = {
		{ 0, EFI_PLATFORM_ACTION_RETURN_CODE_FAILED,
		  EFI_PLATFORM_ACTION_REASON_CODE_INVALID_FRUID },
		{ 2, EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS,
		  EFI_PLATFORM_ACTION_REASON_CODE_NONE },
	};

	char *cper_buf = NULL;
	size_t cper_size = 0;
	FILE *mem = open_memstream(&cper_buf, &cper_size);
	assert(cpad_to_platform_action_event_cper(
		       (const unsigned char *)cpad_buf, cpad_size, requests, 2,
		       mem) == 0);
	fclose(mem);

	json_object *ir =
		cper_buf_to_ir((const unsigned char *)cper_buf, cper_size);
	assert(ir != NULL);
	json_object *header = json_object_object_get(ir, "header");

	//Severity is Platform Action Event (4) and one section per request.
	assert(json_object_get_int(json_object_object_get(
		       json_object_object_get(header, "severity"), "code")) ==
	       4);
	assert(json_object_get_int(
		       json_object_object_get(header, "sectionCount")) == 2);

	//CreatorID is copied from the CPAD into the CPER header.
	json_object *cpad_ir =
		cpad_buf_to_ir((const unsigned char *)cpad_buf, cpad_size);
	const char *cpad_creator = json_object_get_string(json_object_object_get(
		json_object_object_get(cpad_ir, "header"), "creatorID"));
	const char *cper_creator = json_object_get_string(
		json_object_object_get(header, "creatorID"));
	assert(strcmp(cpad_creator, cper_creator) == 0);

	//Section 0 reports CPAD section 0 with Failed / Invalid FRU ID.
	assert(pae_section_int(ir, 0, "cpadSectionIndex") == 0);
	assert(strcmp(pae_section_string(ir, 0, "actionReturnCode"), "0x01") ==
	       0);
	assert(strcmp(pae_section_string(ir, 0, "actionReturnReasonCode"),
		      "0x05") == 0);
	assert(strcmp(pae_section_string(ir, 0, "cpadActionId"), "0x0005") ==
	       0);

	//Section 1 reports CPAD section 2 (a proprietary action) with Success.
	assert(pae_section_int(ir, 1, "cpadSectionIndex") == 2);
	assert(strcmp(pae_section_string(ir, 1, "actionReturnCode"), "0x00") ==
	       0);
	assert(strcmp(pae_section_string(ir, 1, "cpadActionId"), "0x8001") ==
	       0);

	//The produced CPER round-trips back to identical bytes.
	char *roundtrip = NULL;
	size_t roundtrip_size = 0;
	FILE *rt = open_memstream(&roundtrip, &roundtrip_size);
	ir_to_cper(ir, rt);
	fclose(rt);
	assert(roundtrip_size == cper_size);
	assert(memcmp(roundtrip, cper_buf, cper_size) == 0);
	free(roundtrip);

	//Error cases: zero requests and an out-of-range section index.
	FILE *discard = open_memstream(&roundtrip, &roundtrip_size);
	assert(cpad_to_platform_action_event_cper(
		       (const unsigned char *)cpad_buf, cpad_size, requests, 0,
		       discard) != 0);
	PLATFORM_ACTION_EVENT_REQUEST bad = { 99, 0, 0 };
	assert(cpad_to_platform_action_event_cper(
		       (const unsigned char *)cpad_buf, cpad_size, &bad, 1,
		       discard) != 0);
	fclose(discard);
	free(roundtrip);

	json_object_put(cpad_ir);
	json_object_put(ir);
	free(cper_buf);
	free(cpad_buf);
}

static void CpadNewActionIdTests(void)
{
	const struct {
		UINT16 id;
		const char *code;
		const char *name;
	} actions[] = {
		{ CPAD_ACTION_RETRAIN_MEMORY_NEXT_BOOT, "0x0007",
		  "Retrain Memory Next Boot" },
		{ CPAD_ACTION_BOOT_TIME_PPR, "0x0008", "Boot Time PPR" },
		{ CPAD_ACTION_RUN_TIME_PPR, "0x0009", "Run Time PPR" },
		{ CPAD_ACTION_MAP_OUT_PAGE, "0x000A", "Map Out Page" },
		{ CPAD_ACTION_MAP_IN_PAGE, "0x000B", "Map In Page" },
		{ CPAD_ACTION_SPECIFIC_MEMORY_TEST_NEXT_BOOT, "0x000C",
		  "Specific Memory Test Next Boot" },
	};
	const char *types[] = { "os-generic", "unknown" };

	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		assert(actions[i].id == strtoul(actions[i].code, NULL, 16));
		assert(strcmp(action_to_string(actions[i].id),
			      actions[i].name) == 0);

		for (size_t j = 0; j < sizeof(types) / sizeof(types[0]); j++) {
			cpad_log_section_dual_ir_test(types[j], actions[i].id);
			cpad_log_section_dual_binary_test(types[j],
							  actions[i].id);
		}

		UINT16 action_id = actions[i].id;
		char *buf = NULL;
		size_t size = 0;
		FILE *record = generate_cpad_record_memstream(
			&types[0], &action_id, 1, &buf, &size, 0);
		assert(record != NULL);
		json_object *ir = cpad_to_ir(record);
		assert(ir != NULL);
		fclose(record);

		json_object *descriptor = json_object_array_get_idx(
			json_object_object_get(ir, "sectionDescriptors"), 0);
		json_object *action =
			json_object_object_get(descriptor, "actionID");
		assert(strcmp(json_object_get_string(
				      json_object_object_get(action, "code")),
			      actions[i].code) == 0);
		assert(strcmp(json_object_get_string(
				      json_object_object_get(action, "name")),
			      actions[i].name) == 0);
		json_object_put(ir);

		char *out = NULL;
		size_t out_size = 0;
		FILE *mem = open_memstream(&out, &out_size);
		assert(mem != NULL);
		assert(cpad_print_record("test.cpad",
					 (const unsigned char *)buf, size,
					 mem) == 0);
		assert(fclose(mem) == 0);
		char expected[80];
		assert(snprintf(expected, sizeof(expected), "%s (%s)",
				actions[i].code,
				actions[i].name) < (int)sizeof(expected));
		assert(strstr(out, expected) != NULL);
		free(out);

		PLATFORM_ACTION_EVENT_REQUEST request = {
			0, EFI_PLATFORM_ACTION_RETURN_CODE_SUCCESS,
			EFI_PLATFORM_ACTION_REASON_CODE_NONE
		};
		char *cper_buf = NULL;
		size_t cper_size = 0;
		mem = open_memstream(&cper_buf, &cper_size);
		assert(mem != NULL);
		assert(cpad_to_platform_action_event_cper(
			       (const unsigned char *)buf, size, &request, 1,
			       mem) == 0);
		assert(fclose(mem) == 0);
		ir = cper_buf_to_ir((const unsigned char *)cper_buf, cper_size);
		assert(ir != NULL);
		assert(strcmp(pae_section_string(ir, 0, "cpadActionId"),
			      actions[i].code) == 0);
		json_object_put(ir);
		free(cper_buf);
		free(buf);
	}
}

int main(void)
{
	if (GEN_CPAD_EXAMPLES) {
		cpad_create_examples("cpad-os-generic", "os-generic",
				     CPAD_ACTION_REPLACE_PART);
		cpad_create_examples("cpad-unknown", "unknown",
				     CPAD_ACTION_DO_NOTHING);
	}

	OsGenericCpadTests_IRValid();
	OsGenericCpadTests_BinaryEqual();
	UnknownCpadTests_IRValid();
	UnknownCpadTests_BinaryEqual();
	MultiSectionCpadTests();
	CpadHeaderValidationTests();
	CpadActionIdStringTests();
	CpadNewActionIdTests();
	PlatformActionCodeTests();
	CreatePlatformActionCperTests();
	CpadPrintRecordTests();
	CpadCompileTimeAssertions_TwoWayConversion();
	CpadCompileTimeAssertions_ShortcodeNoSpaces();

	//Golden example comparisons.
	cpad_example_section_ir_test("cpad-os-generic");
	cpad_example_section_ir_test("cpad-unknown");

	printf("\n\nCPAD tests completed successfully.\n");
	return 0;
}
