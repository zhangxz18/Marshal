#ifndef RF_HEADER_H
#define RF_HEADER_H

#include <stdint.h>
#include "ns3/header.h"
#include "ns3/buffer.h"

namespace ns3 {

/**
 * \ingroup Cn
 * \brief Header for the Congestion Notification Message
 *
 * This class has two fields: The five-tuple flow id and the quantized
 * congestion level. This can be serialized to or deserialzed from a byte
 * buffer.
 */

class RfHeader : public Header 
{
public:
  RfHeader ();
  RfHeader (const uint16_t fid, const uint32_t delta_nout, const uint32_t pps);
  virtual ~RfHeader () {}
//Setters
  /**
   * \param fid The flow id
   */
  void SetFlow (const uint16_t fid);
  void SetQIndex (const uint8_t qIndex);
  void SetDeltaNout (const uint32_t delta_nout);
  void SetPps (const uint32_t pps);

//Getters
  /**
   * \return The flow id
   */
  uint16_t GetFlow () const;
  uint8_t GetQIndex () const;
  /**
   * \return The quantized feedback value
   */
  uint32_t GetDeltaNout () const;
  uint32_t GetPps () const;

  static TypeId GetTypeId (void);
  virtual TypeId GetInstanceTypeId (void) const;
  virtual void Print (std::ostream &os) const;
  virtual uint32_t GetSerializedSize (void) const;
  virtual void Serialize (Buffer::Iterator start) const;
  virtual uint32_t Deserialize (Buffer::Iterator start);

private:
  uint16_t m_fid;
  uint8_t m_qIndex;
  uint32_t m_delta_nout;
  uint32_t m_pps;
};

}; // namespace ns3

#endif /* RF_HEADER */
