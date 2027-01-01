#include "ftc_upload_owner.h"
#include "ftc_download.h"
#include "ftc_messages.h"
#include "ftc_negotiate.h"
#include "ftc_upload.h"
#include "rdm_v53_transfer.h"
#include <assert.h>

static bool authorize(void *ctx, const v53_manifest_t *request) {
  v53_manifest_t *input = ctx;
  input->id = 99;
  input->size = 100;
  input->digest[0] = 42;
  return request->id == 1;
}

static bool check(void *ctx, const v53_manifest_t *request) {
  (void)ctx;
  return request->id == 1 && request->size == 1 && request->digest[0] == 7;
}

static bool write_chunk(void *ctx, uint64_t offset, const uint8_t *data, size_t count) {
  (void)ctx;
  return offset == 0 && data && count == 1;
}

static bool cancel(void *ctx) {
  (void)ctx;
  return true;
}

static void download(void) {
  uint8_t request[6] = {255,255,255,255,255,255};
  assert(!ftc_encode_download_request(0, FTC_DOWNLOAD_NEXT, request, 6));
  assert(!ftc_encode_download_request(1, 0x80, request, 6));
  assert(!ftc_encode_download_request(1, FTC_DOWNLOAD_RESEND, request, 5));
  assert(request[0] == 255);
  assert(ftc_encode_download_request(254, FTC_DOWNLOAD_RESEND, request, 6));
  assert(request[0] == 254 && request[1] == 2 && !(request[2]|request[3]|request[4]|request[5]));
  uint8_t packet[231] = {4,0x12,0x34,0x56,0x78,254,1};
  uint16_t crc = ftc_packet_crc(packet, sizeof(packet) - 2);
  packet[229] = (uint8_t) (crc >> 8);
  packet[230] = (uint8_t) crc;
  ftc_download_reply_t reply = {0};
  assert(!ftc_decode_download_reply(packet, 231, 253, true, &reply) && !reply.data);
  assert(!ftc_decode_download_reply(packet, 231, 254, false, &reply) && !reply.data);
  assert(ftc_decode_download_reply(packet, 231, 254, true, &reply));
  assert(reply.status == 4 && reply.response_data == 0x12345678 &&
         reply.length == 223 && reply.data == packet + 6);
  packet[6] ^= 1;
  assert(!ftc_decode_download_reply(packet, 231, 254, true, &reply));
  const uint8_t pending[] = {3,0,0,0,10,254,0,0};
  assert(ftc_decode_download_reply(pending, sizeof(pending), 254, false, &reply));
  assert(reply.status == 3 && reply.response_data == 10 && !reply.length);

  uint8_t seen[32] = {0};
  uint8_t entries[86] = {1,0x12,0x34,0x56,0x78};
  entries[43] = 1;
  assert(!ftc_filelist_page(entries, sizeof(entries), seen) && !seen[0]);
  entries[43] = 255;
  assert(!ftc_filelist_page(entries, sizeof(entries), seen) && !seen[0]);
  entries[43] = 254;
  assert(ftc_filelist_page(entries, sizeof(entries), seen));
  assert(!ftc_filelist_page(entries + 43, 43, seen));
  ftc_file_entry_t entry = {0};
  assert(ftc_filelist_entry(entries, sizeof(entries), 0, &entry));
  assert(entry.id == 1 && entry.capabilities == 0x12345678 &&
         entry.description == entries + 5 && entry.suffix == entries + 37);
  assert(!ftc_filelist_entry(entries, sizeof(entries), 2, &entry));
}

static void response_status(void) {
  const uint8_t upload[] = {3,0,0,0,10,0x12,0x34,0x56,0x78};
  ftc_status_t status = {0};
  uint32_t offset = 0;
  assert(!ftc_decode_upload_status(0x20, upload, sizeof(upload), &status, &offset));
  assert(!ftc_decode_upload_status(0x31, upload, 8, &status, &offset));
  assert(!status.code && !offset);
  assert(ftc_decode_upload_status(0x21, upload, sizeof(upload), &status, &offset));
  assert(status.code == 3 && status.data == 10 && offset == 0x12345678);
  const uint8_t cancel_reply[] = {0x87,0x12,0x34,0x56,0x78};
  assert(ftc_decode_status(FTC_CANCEL, 0x31, cancel_reply, sizeof(cancel_reply), &status));
  assert(status.code == 0x87 && status.data == 0x12345678);
  assert(!ftc_decode_status(FTC_FILELIST, 0x21, (const uint8_t[43]){1}, 43, &status));
}

static void negotiate(void) {
  uint8_t pd[30] = {0};
  assert(!ftc_encode_initiate_get(255, 0x0102, 0, pd, sizeof(pd)));
  assert(ftc_encode_initiate_get(7, 0x0102, FTC_FLAG_DOWNLOAD, pd, sizeof(pd)));
  assert(!memcmp(pd, (const uint8_t[]){0,7,1,2,0,2}, 6));
  const uint8_t prefix[] = {7,8,9};
  assert(!ftc_encode_initiate_set(0,7,0x0102,0,3,0xabcd,prefix,3,pd,sizeof(pd)));
  assert(!ftc_encode_initiate_set(5,255,0x0102,0,3,0xabcd,prefix,3,pd,sizeof(pd)));
  assert(!ftc_encode_initiate_set(5,7,0x0102,0,4,0xabcd,prefix,3,pd,sizeof(pd)));
  assert(!ftc_encode_initiate_set(5,7,0x0102,FTC_FLAG_DOWNLOAD,3,0,prefix,3,pd,sizeof(pd)));
  assert(ftc_encode_initiate_set(5,7,0x0102,FTC_FLAG_TEST_MODE,3,0xabcd,prefix,3,pd,sizeof(pd)));
  assert(!memcmp(pd, (const uint8_t[]){5,7,1,2,0,1,0,0,0,3,7,8,9}, 13));
  for (size_t i = 13; i < 26; ++i) assert(!pd[i]);
  assert(pd[26] == 0xab && pd[27] == 0xcd);
  assert(((unsigned)pd[28] << 8 | pd[29]) == ftc_packet_crc(pd, 28));
  ftc_initiate_request_t init = {0};
  assert(!ftc_decode_initiate_set(pd, 29, &init) && !init.prefix);
  pd[28] ^= 1;
  assert(!ftc_decode_initiate_set(pd, sizeof(pd), &init) && !init.prefix);
  pd[28] ^= 1;
  assert(ftc_decode_initiate_set(pd, sizeof(pd), &init));
  assert(init.session == 5 && init.file == 7 && init.version == 0x0102 && init.size == 3 &&
         init.flags == FTC_FLAG_TEST_MODE && init.file_crc == 0xabcd && init.prefix_length == 3 &&
         !memcmp(init.prefix, prefix, sizeof(prefix)));
  pd[25] = 1;
  ftc_write_word(pd + 28, ftc_packet_crc(pd, 28));
  assert(!ftc_decode_initiate_set(pd, sizeof(pd), &init));
  assert(ftc_encode_initiate_set(5,7,0x0102,FTC_FLAG_DOWNLOAD,0,0,prefix,3,pd,sizeof(pd)));
  assert(ftc_decode_initiate_set(pd, sizeof(pd), &init) && init.prefix_length == 16 &&
         init.flags == FTC_FLAG_DOWNLOAD && !init.size && !init.file_crc && !init.prefix[15]);
  assert(!ftc_encode_commit_request(255,1,1,pd,sizeof(pd)));
  assert(!ftc_encode_commit_request(5,1,0,pd,sizeof(pd)));
  assert(ftc_encode_commit_request(5,1,0x8001,pd,sizeof(pd)));
  assert(!memcmp(pd, (const uint8_t[]){5,0x80,1}, 3));
  const uint8_t ack[] = {3,0,0,0,10,0x80,1,0xab,0xcd,1,2,3,4,5,6};
  ftc_commit_reply_t reply = {0};
  assert(!ftc_decode_commit_reply(0x21,ack,14,0x8001,&reply));
  assert(!ftc_decode_commit_reply(0x31,ack,sizeof(ack),1,&reply));
  assert(ftc_decode_commit_reply(0x31,ack,sizeof(ack),0x8001,&reply));
  assert(reply.status.code == 3 && reply.status.data == 10 && reply.flags == 0x8001 &&
         reply.calculated_crc == 0xabcd && !memcmp(reply.expected_uid,ack+9,6));
}

int main(void) {
  negotiate();
  download();
  response_status();
  // Count valid lengths for GET, GET_RESPONSE, SET, SET_RESPONSE.
  const unsigned counts[][4] = {
    {1, 1, 1, 1}, {1, 1, 225, 1}, {1, 2, 1, 1},
    {0, 0, 1, 1}, {1, 5, 0, 0}, {1, 224, 0, 0}
  };
  const uint8_t classes[] = {0x20, 0x21, 0x30, 0x31};
  for (unsigned pid = 0; pid < 6; ++pid) {
    for (unsigned cc = 0; cc < 4; ++cc) {
      unsigned hits = 0;
      for (unsigned n = 0; n <= 255; ++n)
        hits += ftc_message_length(0x1200 + pid, classes[cc], n);
      assert(hits == counts[pid][cc]);
    }
    assert(!ftc_message_length(0x1200 + pid, 0x10, 0));
  }
  assert(!ftc_message_length(0x1206, 0x20, 0));

  assert(ftc_packet_crc((const uint8_t *) "123456789", 9) == 0x4b37);
  uint8_t pd[231] = {1, 0, 0, 0, 4};
  ftc_block_t decoded = {0};
  for (size_t n = 0; n <= 224; ++n) {
    uint16_t crc = ftc_packet_crc(pd, n + 5);
    pd[n + 5] = crc >> 8;
    pd[n + 6] = crc & 255;
    assert(ftc_decode_upload(pd, n + 7, 1, 224, 4 + n, &decoded));
    assert(decoded.offset == 4 && decoded.length == n && decoded.data == pd + 5);
    assert(!ftc_decode_upload(pd, n + 7, 2, 224, 4 + n, &decoded));
    pd[n + 6] ^= 1;
    assert(!ftc_decode_upload(pd, n + 7, 1, 224, 4 + n, &decoded));
  }

  v53_manifest_t input = {.id = 1, .size = 1, .digest = {7}};
  v53_ops_t ops = {&input, authorize, check, write_chunk, check, check, cancel};
  v53_transfer_t transfer = {0};
  assert(v53_init(&transfer, &ops, 1, 1));
  assert(v53_begin(&transfer, &input, true));
  assert(transfer.last_id == 1);
  v53_product_t product = {.core = transfer, .epoch = 12, .principal = 23};
  uint8_t packet[8] = {1, 0, 0, 0, 0, input.digest[0]};
  uint16_t checksum = ftc_packet_crc(packet, 6);
  packet[6] = checksum >> 8;
  packet[7] = checksum & 255;
  assert(!ftc_owner_upload(&product, 11, 23, 1, 1, 1, packet, 8, true));
  assert(!ftc_owner_upload(&product, 12, 24, 1, 1, 1, packet, 8, true));
  assert(!ftc_owner_upload(&product, 12, 23, 1, 2, 1, packet, 8, true));
  assert(product.core.offset == 0);
  assert(ftc_owner_upload(&product, 12, 23, 1, 1, 1, packet, 8, true));
  assert(!ftc_owner_upload(&product, 12, 23, 1, 1, 1, packet, 8, true));
  assert(product.core.offset == 1);
  assert(v53_write(&transfer, 1, 0, input.digest, 1, true));
  assert(v53_verify(&transfer, 1, true));
  assert(v53_activate(&transfer, 1, true, true));
}
