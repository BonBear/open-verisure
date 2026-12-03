#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "nfc.h"

static void test_bcc(void)
{
  const uint8_t ok[5]  = { 0xDEu, 0xADu, 0xBEu, 0xEFu, (uint8_t)(0xDEu ^ 0xADu ^ 0xBEu ^ 0xEFu) };
  const uint8_t bad[5] = { 0xDEu, 0xADu, 0xBEu, 0xEFu, 0x00u };

  assert(!nfc_verify_uid_bcc(NULL));
  assert(nfc_verify_uid_bcc(ok));
  assert(!nfc_verify_uid_bcc(bad));
}

static void test_uid4(void)
{
  const uint8_t cl1[5] = { 0x12u, 0x34u, 0x56u, 0x78u, (uint8_t)(0x12u ^ 0x34u ^ 0x56u ^ 0x78u) };
  nfc_tag_t tag;
  memset(&tag, 0, sizeof(tag));
  bool need_cl2 = true;

  assert(nfc_parse_cl1(cl1, 0x08u, &tag, &need_cl2));
  assert(!need_cl2);
  assert(tag.uid_len == 4u);
  assert(tag.sak == 0x08u);
  assert(memcmp(tag.uid, cl1, 4u) == 0);

  /* Reject single-size UID if SAK cascade bit (0x04) is unexpectedly set. */
  assert(!nfc_parse_cl1(cl1, 0x04u, &tag, &need_cl2));
}

static void test_uid7(void)
{
  /* Example 7-byte NTAG/DESFire UID: 04 A1 B2 C3 D4 E5 F6 */
  const uint8_t cl1[5] = { 0x88u, 0x04u, 0xA1u, 0xB2u, (uint8_t)(0x88u ^ 0x04u ^ 0xA1u ^ 0xB2u) };
  const uint8_t cl2[5] = { 0xC3u, 0xD4u, 0xE5u, 0xF6u, (uint8_t)(0xC3u ^ 0xD4u ^ 0xE5u ^ 0xF6u) };
  const uint8_t want[7] = { 0x04u, 0xA1u, 0xB2u, 0xC3u, 0xD4u, 0xE5u, 0xF6u };
  nfc_tag_t tag;
  memset(&tag, 0, sizeof(tag));
  bool need_cl2 = false;

  /* Reject cascade tag if SAK cascade bit is clear. */
  assert(!nfc_parse_cl1(cl1, 0x00u, &tag, &need_cl2));

  assert(nfc_parse_cl1(cl1, 0x04u, &tag, &need_cl2));
  assert(need_cl2);

  /* Reject bad CL2 BCC or triple-size cascade tag in CL2. */
  uint8_t bad_cl2[5];
  memcpy(bad_cl2, cl2, sizeof(bad_cl2));
  bad_cl2[4] ^= 0x01u;
  assert(!nfc_parse_cl2(cl1, bad_cl2, 0x00u, &tag));
  assert(!nfc_parse_cl2(cl1, cl2, 0x04u, &tag));

  const uint8_t triple_cl2[5] = { 0x88u, 0x11u, 0x22u, 0x33u, (uint8_t)(0x88u ^ 0x11u ^ 0x22u ^ 0x33u) };
  assert(!nfc_parse_cl2(cl1, triple_cl2, 0x00u, &tag));

  assert(nfc_parse_cl2(cl1, cl2, 0x20u, &tag));
  assert(tag.uid_len == 7u);
  assert(tag.sak == 0x20u);
  assert(memcmp(tag.uid, want, 7u) == 0);
}

static void test_null_guards(void)
{
  const uint8_t cl1[5] = { 0x11u, 0x22u, 0x33u, 0x44u, (uint8_t)(0x11u ^ 0x22u ^ 0x33u ^ 0x44u) };
  nfc_tag_t tag;
  bool need_cl2 = false;

  assert(!nfc_parse_cl1(NULL, 0x08u, &tag, &need_cl2));
  assert(!nfc_parse_cl1(cl1, 0x08u, NULL, &need_cl2));
  assert(!nfc_parse_cl1(cl1, 0x08u, &tag, NULL));
  assert(!nfc_parse_cl2(NULL, cl1, 0x00u, &tag));
  assert(!nfc_parse_cl2(cl1, NULL, 0x00u, &tag));
  assert(!nfc_parse_cl2(cl1, cl1, 0x00u, NULL));
}

int main(void)
{
  test_bcc();
  test_uid4();
  test_uid7();
  test_null_guards();
  puts("test_nfc: PASS");
  return 0;
}
