#pragma once
#include "ftc_upload.h"
#include "rdm_v53_transfer.h"

// Serialized application task. The dispatcher supplies the pinned session
// negotiated at initiation and the independently authenticated caller.
static inline bool ftc_owner_upload(v53_product_t *product, uint64_t epoch,
                                    uint64_t principal, uint64_t transfer_id,
                                    uint8_t session, size_t block_size,
                                    const uint8_t *pd, size_t length, bool gate) {
  if (!product || !principal || !epoch || !transfer_id || !session || session == 255 ||
      product->epoch != epoch || product->principal != principal)
    return false;
  const v53_transfer_t *transfer = &product->core;
  if (transfer->state != V53_RECEIVING || transfer->manifest.id != transfer_id ||
      transfer->manifest.size > UINT32_MAX || block_size > transfer->chunk_limit)
    return false;
  ftc_block_t block;
  if (!ftc_decode_upload(pd, length, session, block_size, (uint32_t) transfer->manifest.size, &block) ||
      block.offset != transfer->offset || block.length == 0)
    return false;
  return v53_product_write(product, epoch, principal, transfer_id, block.offset,
                           block.data, block.length, gate);
}
