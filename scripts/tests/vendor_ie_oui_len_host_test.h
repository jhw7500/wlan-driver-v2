/* The layer-independent part of the host test for issue #147: the checks, the
 * buffers and the scenario loop.  vendor_ie_oui_len_mlan_host_test.c and
 * vendor_ie_oui_len_moal_host_test.c include it behind the system headers and
 * the driver headers.  It is a header of its own because the functions of the
 * issue lie in two layers that cannot share a translation unit: mlan redefines
 * memcmp() with four arguments, the mlinux functions call the one with three.
 *
 * The functions walk a list of elements and tell vendor elements apart by the
 * four bytes behind the element header, the OUI and the OUI type.  A vendor
 * element whose length field is 0 to 3 does not hold those four bytes.  Every
 * function gets three shapes of input:
 *  - short:           one vendor element with the first 0 to 3 bytes of the
 *                     OUI and OUI type that the function looks for
 *  - full:            one vendor element that holds all four
 *  - short_then_full: an empty vendor element in front of a full one
 *
 * A function that reads further into a vendor element than the OUI and OUI
 * type also gets the elements that hold those four bytes and end before the
 * last byte it reads: its short_end names the first body length that holds
 * all it reads.  A function that compares the OUI alone reads three bytes, and
 * its short_end is three.
 *
 * The runner builds the test twice.
 *  - guard build: the buffer is followed by GUARD bytes.  Behind a short
 *    element they hold the rest of the OUI and OUI type, so a read behind it
 *    finds a match there and the function's result shows it; they stand for
 *    the next element of a longer list.  In the other two shapes they are
 *    zero.
 *  - address sanitizer build (VENDOR_IE_TEST_NO_GUARD): the buffer has its
 *    exact size, so the sanitizer stops the test at the first read behind it.
 *
 * [change] checks fail on the code before #147.  [keep] checks hold on both.
 *
 * With one argument the test runs only the scenario of that name.
 */
#ifdef VENDOR_IE_TEST_NO_GUARD
#define GUARD 0
#else
#define GUARD 8
#endif

/* the OUI and the OUI type: what the functions compare of a vendor element */
#define OUI_TYPE_LEN 4
#define VENDOR_ELEMENT_ID 221
#define ELEMENT_HDR_LEN 2

enum shape { SHAPE_SHORT, SHAPE_FULL, SHAPE_SHORT_THEN_FULL };

struct subject {
	const char *name;
	/* the OUI and OUI type that the function looks for */
	t_u8 oui_type[OUI_TYPE_LEN];
	/* body length of an element that the function takes for them */
	t_u8 full_len;
	/* Call the function with one list of elements and check what it made
	 * of it.  body_len is the body length of the short element.
	 */
	void (*check)(const char *scenario, enum shape shape, t_u8 body_len,
		      t_u8 *ie, t_u32 len);
	/* body lengths below this one are short for the function: OUI_TYPE_LEN
	 * unless it reads further into the element than the OUI and OUI type
	 * or compares the OUI alone
	 */
	t_u8 short_end;
};

static int failures;
static int change_checks;
static int keep_checks;
static int harness_errors;

static void expect_long(const char *kind, const char *scenario, long actual,
			long expected, const char *name)
{
	if (kind[0] == 'c')
		change_checks++;
	else
		keep_checks++;
	if (actual == expected) {
		printf("PASS vendor-ie [%s]: %s: %s = %ld\n", kind, scenario,
		       name, actual);
	} else {
		printf("FAIL vendor-ie [%s]: %s: %s = %ld, expected %ld\n",
		       kind, scenario, name, actual, expected);
		failures++;
	}
}

/* Write one vendor element with body_len bytes of body: as much of the OUI and
 * OUI type as fits, then zeroes.  Returns the position behind it.
 */
static t_u8 *put_vendor_element(t_u8 *pos, const t_u8 *oui_type, t_u8 body_len)
{
	t_u8 i;

	*pos++ = VENDOR_ELEMENT_ID;
	*pos++ = body_len;
	for (i = 0; i < body_len; i++)
		*pos++ = i < OUI_TYPE_LEN ? oui_type[i] : 0;
	return pos;
}

/* Build the list of elements of one scenario in a buffer of its exact size.
 * The guard build puts the bytes that a short element lacks of the OUI and OUI
 * type behind the buffer.
 */
static t_u8 *build_list(const struct subject *subject, enum shape shape,
			t_u8 body_len, t_u32 *len)
{
	t_u32 size = 0;
	t_u8 *buf, *pos;

	if (shape != SHAPE_FULL)
		size += ELEMENT_HDR_LEN + body_len;
	if (shape != SHAPE_SHORT)
		size += ELEMENT_HDR_LEN + subject->full_len;
	buf = malloc(size + GUARD);
	if (!buf)
		return NULL;
	pos = buf;
	if (shape != SHAPE_FULL)
		pos = put_vendor_element(pos, subject->oui_type, body_len);
	if (shape != SHAPE_SHORT)
		pos = put_vendor_element(pos, subject->oui_type,
					 subject->full_len);
#if GUARD
	__builtin_memset(pos, 0, GUARD);
	if (shape == SHAPE_SHORT && body_len < OUI_TYPE_LEN)
		__builtin_memcpy(pos, subject->oui_type + body_len,
				 OUI_TYPE_LEN - body_len);
#endif
	*len = size;
	return buf;
}

static int run_scenario(const struct subject *subject, enum shape shape,
			t_u8 body_len, const char *only)
{
	char scenario[96];
	t_u32 len = 0;
	t_u8 *ie;

	if (shape == SHAPE_SHORT)
		snprintf(scenario, sizeof(scenario), "%s_short_%u",
			 subject->name, body_len);
	else
		snprintf(scenario, sizeof(scenario), "%s_%s", subject->name,
			 shape == SHAPE_FULL ? "full" : "short_then_full");
	if (only && strcmp(only, scenario))
		return 0;
	ie = build_list(subject, shape, body_len, &len);
	if (!ie) {
		harness_errors++;
		return 1;
	}
	subject->check(scenario, shape, body_len, ie, len);
	free(ie);
	return 1;
}

/* Run every scenario, or the one named only.  Returns the exit status. */
static int run_subjects(const char *layer, const struct subject *subjects,
			int count, const char *only)
{
	int ran = 0;
	int i;
	t_u8 body_len;

	for (i = 0; i < count; i++) {
		for (body_len = 0; body_len < subjects[i].short_end; body_len++)
			ran += run_scenario(&subjects[i], SHAPE_SHORT,
					    body_len, only);
		ran += run_scenario(&subjects[i], SHAPE_FULL, 0, only);
		ran += run_scenario(&subjects[i], SHAPE_SHORT_THEN_FULL, 0,
				    only);
	}
	if (!ran) {
		fprintf(stderr, "vendor-ie %s: unknown scenario: %s\n", layer,
			only ? only : "(none)");
		return 2;
	}
	printf("vendor-ie %s: %d scenario(s), %d [change] and %d [keep] check(s), %d failure(s), %d harness error(s)\n",
	       layer, ran, change_checks, keep_checks, failures,
	       harness_errors);
	return failures || harness_errors ? 1 : 0;
}
