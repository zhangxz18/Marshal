#include "int-header.h"

namespace ns3 {

const uint64_t IntHop::lineRateValues[8] = {25000000000lu,50000000000lu,100000000000lu,200000000000lu,400000000000lu,40000000000lu,0,0};
uint32_t IntHop::multi = 1;

IntHeader::Mode IntHeader::mode = NONE;
int IntHeader::pint_bytes = 2;

IntHeader::IntHeader()  {
	if (mode == POSEIDON){
		for (uint32_t i = 0; i < maxHop; i++){
			poseidon_hop[i] = {0};
		}
			poseidon_nhop = 0;
			poseidon_pts = 0;

	}else{
		for (uint32_t i = 0; i < maxHop; i++){
			hop[i] = {0};
		}
		nhop = 0;
	}
}

uint32_t IntHeader::GetStaticSize(){
	if (mode == NORMAL){
		return sizeof(hop) + sizeof(nhop);
	}else if (mode == TS){
		return sizeof(ts);
	}else if (mode == PINT){
		return sizeof(pint);
	}else if (mode == POSEIDON){
		return sizeof(poseidon_hop) + sizeof(poseidon_pts) + sizeof(poseidon_nhop);
	}else {
		return 0;
	}
}

void IntHeader::PushHop(uint64_t time, uint64_t bytes, uint32_t qlen, uint64_t rate){
	// only do this in INT mode
	if (mode == NORMAL){
		uint32_t idx = nhop % maxHop;
		hop[idx].Set(time, bytes, qlen, rate);
		nhop++;
	} else if (mode == POSEIDON){
		uint32_t idx = poseidon_nhop % maxHop;
		poseidon_hop[idx].Set(time, bytes, qlen, rate);
		poseidon_nhop++;
	}
}

void IntHeader::Serialize (Buffer::Iterator start) const{
	Buffer::Iterator i = start;
	if (mode == NORMAL){
		for (uint32_t j = 0; j < maxHop; j++){
			i.WriteU32(hop[j].buf[0]);
			i.WriteU32(hop[j].buf[1]);
		}
		i.WriteU16(nhop);
	}else if (mode == TS){
		i.WriteU64(ts);
	}else if (mode == PINT){
		if (pint_bytes == 1)
			i.WriteU8(pint.power_lo8);
		else if (pint_bytes == 2)
			i.WriteU16(pint.power);
	}else if (mode == POSEIDON){
		for (uint32_t j = 0; j < maxHop; j++){
			i.WriteU32(poseidon_hop[j].buf[0]);
			i.WriteU32(poseidon_hop[j].buf[1]);
		}
		i.WriteU64(poseidon_pts);
		i.WriteU16(poseidon_nhop);
	}
}

uint32_t IntHeader::Deserialize (Buffer::Iterator start){
	Buffer::Iterator i = start;
	if (mode == NORMAL){
		for (uint32_t j = 0; j < maxHop; j++){
			hop[j].buf[0] = i.ReadU32();
			hop[j].buf[1] = i.ReadU32();
		}
		nhop = i.ReadU16();
	}else if (mode == TS){
		ts = i.ReadU64();
	}else if (mode == PINT){
		if (pint_bytes == 1)
			pint.power_lo8 = i.ReadU8();
		else if (pint_bytes == 2)
			pint.power = i.ReadU16();
	}else if (mode == POSEIDON){
		for (uint32_t j = 0; j < maxHop; j++){
			poseidon_hop[j].buf[0] = i.ReadU32();
			poseidon_hop[j].buf[1] = i.ReadU32();
		}
		poseidon_pts = i.ReadU64();
		poseidon_nhop = i.ReadU16();
	}
	return GetStaticSize();
}

uint64_t IntHeader::GetTs(void){
	if (mode == TS)
		return ts;
	if (mode == POSEIDON)
		return poseidon_pts;
	return 0;
}

uint16_t IntHeader::GetPower(void){
	if (mode == PINT)
		return pint_bytes == 1 ? pint.power_lo8 : pint.power;
	return 0;
}
void IntHeader::SetPower(uint16_t power){
	if (mode == PINT){
		if (pint_bytes == 1)
			pint.power_lo8 = power;
		else
			pint.power = power;
	}
}

}
