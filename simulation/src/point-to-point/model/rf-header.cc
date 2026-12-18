#include "rf-header.h"
#include "ns3/buffer.h"
#include "ns3/log.h"

NS_LOG_COMPONENT_DEFINE ("RfHeader");

namespace ns3 {

RfHeader::RfHeader ()
{
  m_fid = 0;
  m_delta_nout = 0;
  m_pps = 0;
}

RfHeader::RfHeader (const uint16_t fid, const uint32_t delta_nout, const uint32_t pps)
{
  m_fid = fid;
  m_delta_nout = delta_nout;
  m_pps = pps;
}

void RfHeader::SetFlow (const uint16_t fid)
{
  m_fid = fid;
}

void RfHeader::SetQIndex (const uint8_t qIndex)
{
  m_qIndex = qIndex;
}

void RfHeader::SetDeltaNout (const uint32_t delta_nout)
{
  m_delta_nout = delta_nout;
}

void RfHeader::SetPps (const uint32_t pps)
{
  m_pps = pps;
}

uint16_t RfHeader::GetFlow () const
{
  return m_fid;
}

uint8_t RfHeader::GetQIndex () const
{
  return m_qIndex;
}

uint32_t RfHeader::GetDeltaNout () const
{
  return m_delta_nout;
}

uint32_t RfHeader::GetPps () const
{
  return m_pps;
}

TypeId RfHeader::GetTypeId (void)
{
  static TypeId tid = TypeId ("ns3::RfHeader")
    .SetParent<Header> ()
    .AddConstructor<RfHeader> ();
  return tid;
}

TypeId RfHeader::GetInstanceTypeId (void) const
{
  return GetTypeId ();
}

void RfHeader::Print (std::ostream &os) const
{
  os << "RfHeader: fid=" << m_fid << " qIndex=" << m_qIndex << " delta_nout=" << m_delta_nout << " pps=" << m_pps;
}

uint32_t RfHeader::GetSerializedSize (void) const
{
  return sizeof(m_fid) + sizeof(m_qIndex) + sizeof(m_delta_nout) + sizeof(m_pps);
}

void RfHeader::Serialize (Buffer::Iterator start) const
{
  start.WriteU16 (m_fid);
  start.WriteU8 (m_qIndex);
  start.WriteU32 (m_delta_nout);
  start.WriteU32 (m_pps);
}

uint32_t RfHeader::Deserialize (Buffer::Iterator start)
{
  m_fid = start.ReadU16 ();
  m_qIndex = start.ReadU8 ();
  m_delta_nout = start.ReadU32 ();
  m_pps = start.ReadU32 ();
  return GetSerializedSize ();
}

} // namespace ns3