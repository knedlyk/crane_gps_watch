// Copyright (C) 2014 - 2015 mru@sisyphus.teil.cc
//
// Watch interface: read data from device, parse it.
//
// Provides all parsed data via the "Callback" interface.
//


#include <ostream>
#include <iostream>
#include <algorithm>
#include <vector>
#include <list>
#include <iomanip>
#include <stdexcept>
#include <fstream>

#include <cassert>
#include <ctime>
#include <cmath>
#include <cstring>

#include "DataTypes.hpp"
#include "MemoryBlock.hpp"
#include "Callback.hpp"

#include "Watch.hpp"


static int16_t parse_int16(WatchMemoryBlock::mem_it_t it) {
    return *it + ( *(it+1) << 8 );
}

static int16_t parse_int16_advance(WatchMemoryBlock::mem_it_t& it) {
    auto val = parse_int16(it);
    it += 2;
    return val;
}

static int32_t parse_int32(WatchMemoryBlock::mem_it_t it) {
    return *it + ( *(it+1) << 8 ) + ( *(it+2) << 16 ) + ( *(it+3) << 24 );
}

static int32_t parse_int32_advance(WatchMemoryBlock::mem_it_t& it) {
    auto val = parse_int32(it);
    it += 4;
    return val;
}

Watch::Watch(std::shared_ptr<DeviceInterface> device) : br(), device(device) {
}

void Watch::addRecipient(std::shared_ptr<Callback> c) {
    br.addRecipient(c);
}

void Watch::parse() {
    parseBlock0();
}

void Watch::clearWorkouts() {
    // ensure we are connected
    std::string version = device->readVersion();

    // XXX don't read the block0 twice if read already.
    // as an future improvement.

    // read block 0, we need to write it back later
    WatchMemoryBlock cb(0, 1);
    readBlock(cb);

    std::fill(cb.memory.begin()+0xe0, cb.memory.begin()+0xe0+0x10, 0xff);
    *(cb.memory.begin()+0xe0) = 0xfe;

    // clear toc
    std::fill(cb.memory.begin()+0x100, cb.memory.begin()+0x100+0x100, 0xff);

    // download settings again
    writeBlock(cb);
}

void Watch::downloadEPO(const std::string& epo_fn) {
    // MediaTek EPO-II support for current EPO.DAT files.
    //
    // EPO-II:
    //   32 satellite records per 6-hour set
    //   72 bytes per satellite record
    //   2304 bytes per set
    //
    // Stored MTK packet:
    //   04 24 e3 00 d2 02 <seq_lo> <seq_hi>
    //   2 * 72 bytes EPO-II data
    //   72 bytes zero padding
    //   XOR checksum
    //   0d 0a
    //
    // Watch EPO area: blocks 0xe6..0xf3 = 57344 bytes.
    // 15 complete sets fit: 240 data frames + one terminator.

    const size_t epo_set_size = 2304;
    const size_t sat_size = 72;
    const size_t sats_per_set = 32;
    const size_t sats_per_frame = 2;
    const size_t frames_per_set = sats_per_set / sats_per_frame;
    const size_t frame_size = 227;
    const size_t max_sets = 15;
    const time_t gps_epoch_offset = 315964786;

    std::ifstream epo(epo_fn.c_str(), std::ios_base::in | std::ios_base::binary);
    if (!epo.good()) {
        throw std::runtime_error("Failed to open EPO file");
    }

    epo.seekg(0, std::ios_base::end);
    std::streamoff file_size_off = epo.tellg();
    epo.seekg(0, std::ios_base::beg);

    if (file_size_off <= 0 ||
        (static_cast<size_t>(file_size_off) % epo_set_size) != 0) {
        throw std::runtime_error(
            "Failed to parse EPO-II file: size is not a multiple of 2304 bytes");
    }

    const size_t total_sets =
        static_cast<size_t>(file_size_off) / epo_set_size;

    if (total_sets < max_sets) {
        throw std::runtime_error(
            "Failed to parse EPO-II file: fewer than 15 complete sets");
    }

    // EPO-II records in one set repeat the same 3-byte GPS-hour value.
    unsigned char probe[75];
    epo.read(reinterpret_cast<char*>(probe), sizeof(probe));
    if (!epo ||
        probe[0] != probe[72] ||
        probe[1] != probe[73] ||
        probe[2] != probe[74]) {
        throw std::runtime_error(
            "Input does not look like a MediaTek EPO-II file");
    }

    time_t now = ::time(NULL);
    size_t selected_set = 0;
    bool found_current = false;

    for (size_t s = 0; s < total_sets; ++s) {
        unsigned char h[3];

        epo.clear();
        epo.seekg(static_cast<std::streamoff>(s * epo_set_size),
                  std::ios_base::beg);
        epo.read(reinterpret_cast<char*>(h), 3);
        if (!epo) {
            throw std::runtime_error(
                "Failed while scanning EPO-II timestamps");
        }

        const unsigned gps_hours =
            static_cast<unsigned>(h[0]) |
            (static_cast<unsigned>(h[1]) << 8) |
            (static_cast<unsigned>(h[2]) << 16);

        const time_t set_start =
            gps_epoch_offset + static_cast<time_t>(gps_hours) * 3600;

        if ((now >= set_start && now < set_start + 6 * 3600) ||
            now < set_start) {
            selected_set = s;
            found_current = true;
            break;
        }
    }

    if (!found_current) {
        selected_set = total_sets - max_sets;
    }

    if (selected_set + max_sets > total_sets) {
        selected_set = total_sets - max_sets;
    }

    unsigned char start_h[3];
    unsigned char end_h[3];

    epo.clear();
    epo.seekg(static_cast<std::streamoff>(selected_set * epo_set_size),
              std::ios_base::beg);
    epo.read(reinterpret_cast<char*>(start_h), 3);

    epo.seekg(static_cast<std::streamoff>(
                  (selected_set + max_sets - 1) * epo_set_size),
              std::ios_base::beg);
    epo.read(reinterpret_cast<char*>(end_h), 3);

    if (!epo) {
        throw std::runtime_error(
            "Failed to read selected EPO-II timestamps");
    }

    const unsigned start_hours =
        static_cast<unsigned>(start_h[0]) |
        (static_cast<unsigned>(start_h[1]) << 8) |
        (static_cast<unsigned>(start_h[2]) << 16);

    const unsigned last_hours =
        static_cast<unsigned>(end_h[0]) |
        (static_cast<unsigned>(end_h[1]) << 8) |
        (static_cast<unsigned>(end_h[2]) << 16);

    const time_t epo_start =
        gps_epoch_offset + static_cast<time_t>(start_hours) * 3600;

    const time_t epo_end =
        gps_epoch_offset + static_cast<time_t>(last_hours + 6) * 3600;

    struct tm epo_eol;
    struct tm* epo_eol_p = ::gmtime(&epo_end);
    if (!epo_eol_p) {
        throw std::runtime_error(
            "Failed to calculate EPO-II expiry time");
    }
    epo_eol = *epo_eol_p;

    std::cout << "EPO-II file contains " << total_sets
              << " sets; using sets "
              << (selected_set + 1) << ".."
              << (selected_set + max_sets) << std::endl;

    struct tm* start_tm = ::gmtime(&epo_start);
    if (start_tm) {
        std::cout << "EPO-II valid from " << asctime(start_tm);
    }
    std::cout << "EPO-II valid until " << asctime(&epo_eol);

    WatchMemoryBlock mb(0xe6, 1 + 0xf3 - 0xe6);
    std::fill(mb.memory.begin(), mb.memory.end(), 0x00);

    WatchMemoryBlock::mem_it_t it = mb.memory.begin();
    WatchMemoryBlock::mem_it_t metadata_begin = mb.memory.end() - 44;

    epo.clear();
    epo.seekg(static_cast<std::streamoff>(selected_set * epo_set_size),
              std::ios_base::beg);

    unsigned seq = 0;
    std::vector<unsigned char> real_data(sat_size * sats_per_frame);

    for (size_t set = 0; set < max_sets; ++set) {
        for (size_t frame = 0; frame < frames_per_set; ++frame) {
            if ((metadata_begin - it) <
                static_cast<ptrdiff_t>(frame_size)) {
                throw std::runtime_error(
                    "EPO-II frames do not fit in watch memory");
            }

            WatchMemoryBlock::mem_it_t frame_begin = it;

            *it++ = 0x04;
            *it++ = 0x24;
            *it++ = 0xe3;
            *it++ = 0x00;
            *it++ = 0xd2;
            *it++ = 0x02;
            *it++ = seq & 0xff;
            *it++ = (seq >> 8) & 0xff;

            epo.read(reinterpret_cast<char*>(&real_data[0]),
                     real_data.size());

            if (!epo) {
                throw std::runtime_error(
                    "Unexpected end of EPO-II file");
            }

            for (size_t i = 0; i < real_data.size(); ++i) {
                *it++ = real_data[i];
            }

            for (size_t i = 0; i < sat_size; ++i) {
                *it++ = 0x00;
            }

            unsigned char cs = 0;
            WatchMemoryBlock::mem_it_t cs_it = frame_begin + 2;
            while (cs_it < it) {
                cs ^= *cs_it++;
            }

            *it++ = cs;
            *it++ = 0x0d;
            *it++ = 0x0a;

            ++seq;
        }
    }

    if ((metadata_begin - it) <
        static_cast<ptrdiff_t>(frame_size)) {
        throw std::runtime_error(
            "EPO-II terminator does not fit in watch memory");
    }

    WatchMemoryBlock::mem_it_t term_begin = it;

    *it++ = 0x04;
    *it++ = 0x24;
    *it++ = 0xe3;
    *it++ = 0x00;
    *it++ = 0xd2;
    *it++ = 0x02;
    *it++ = 0xff;
    *it++ = 0xff;

    while ((it - term_begin) <
           static_cast<ptrdiff_t>(frame_size - 3)) {
        *it++ = 0x00;
    }

    unsigned char term_cs = 0;
    WatchMemoryBlock::mem_it_t term_cs_it = term_begin + 2;
    while (term_cs_it < it) {
        term_cs ^= *term_cs_it++;
    }

    *it++ = term_cs;
    *it++ = 0x0d;
    *it++ = 0x0a;

    static const unsigned char metadata[44] = {
        0x2C,0x01,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x0D,0x00,0x00,0x00, 0xF3,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00, 0xB0,0xEE,0x2E,0x02,
        0xDC,0xAE,0x57,0x00, 0x00,0x00,0x00,0x00,
        0x01,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00
    };

    std::copy(metadata, metadata + sizeof(metadata), metadata_begin);

    std::cout << "Generated " << seq
              << " EPO-II data frames + terminator; "
              << (metadata_begin - it)
              << " bytes unused before metadata"
              << std::endl;

writeBlock(mb);

std::cout << "EPO-II flash write completed successfully." << std::endl;

// Some firmware variants do not acknowledge this command.
// It only appears to update the menu-displayed AGPS expiry date.
// device->setEpoEol(epo_eol.tm_year - 100,
//                   epo_eol.tm_mon + 1,
//                   epo_eol.tm_mday);
}




void Watch::dumpEPO(const std::string& output_fn) {
    WatchMemoryBlock mb(0xe6, 1 + 0xf3 - 0xe6);
    readBlock(mb);

    std::ofstream out(output_fn.c_str(),
                      std::ios_base::out | std::ios_base::binary | std::ios_base::trunc);
    if (!out.good()) {
        throw std::runtime_error("Failed to open EPO dump output file");
    }

    out.write(reinterpret_cast<const char*>(&mb.memory[0]),
              static_cast<std::streamsize>(mb.memory.size()));
    if (!out.good()) {
        throw std::runtime_error("Failed while writing EPO dump");
    }

    out.close();
    std::cout << "Dumped EPO flash blocks 0xe6..0xf3 to "
              << output_fn << " (" << mb.memory.size() << " bytes)"
              << std::endl;
}


void Watch::parseGpsEle(GpsEle& l, WatchMemoryBlock::mem_it_t it) {
    l.ele = parse_int16(it);
}

void Watch::parseGpsLocation(GpsLocation& l, WatchMemoryBlock::mem_it_t it) {
    l.loc = parse_int32(it);
}

void Watch::parseGpsTimeUpd(GpsTimeUpd& t, WatchMemoryBlock::mem_it_t it) {
    t.mm = *it++;
    t.ss = *it++;
}

void Watch::parseGpsTime(GpsTime& t, WatchMemoryBlock::mem_it_t it, unsigned timezone) {
    // parses 6 bytes.
    t.time.tm_year = 100 + *it++;
    t.time.tm_mon = *it++ - 1;
    t.time.tm_mday = *it++;
    t.time.tm_hour = *it++;
    t.time.tm_min = *it++;
    t.time.tm_sec = *it++;
#ifndef __MINGW32__
    t.time.tm_gmtoff = ((timezone - 24)/2)*3600 + ((timezone - 24)%2)*1800;
#endif
    t.mktime();
}

void Watch::parseSample(WatchInfo& wi, SampleInfo& si, WatchMemoryBlock::mem_it_t& it) {

    auto type = *it;
    si.fb = type;
    si.sb = *(it+1);
    switch (type) {
        case 0x00: 
            {
                si.type = SampleInfo::Full;
                si.hr = *(it+24);
                si.fix = si.sb;
                parseGpsTime(si.time, it+2, wi.timezone);
                parseGpsLocation(si.lon, it+8);
                parseGpsLocation(si.lat, it+12);
                parseGpsEle(si.ele, it+16);

                si.orientation = parse_int16(it+18);
                si.speed = parse_int16(it+20);
                si.distance = parse_int16(it+22);

                it += 25;
                break;
            }
        case 0x01: 
            {
                si.type = SampleInfo::Diff;
                si.hr = *(it+20);
                si.fix = si.sb;
                parseGpsTimeUpd(si.time_upd, it+2);
                parseGpsLocation(si.lon, it+4);
                parseGpsLocation(si.lat, it+8);
                parseGpsEle(si.ele, it+12);

                si.orientation = parse_int16(it+14);
                si.speed = parse_int16(it+16);
                si.distance = parse_int16(it+18);

                it += 21;
                break;
            }
        case 0x02: 
            {
                si.type = SampleInfo::TimeOnly;
                si.hr = 0;
                si.fix = 0;
                parseGpsTimeUpd(si.time_upd, it+1);
                it += 3;
                break;
            }
        case 0x03: 
            {
                si.type = SampleInfo::HrOnly;
                si.hr = *(it+7);
                si.fix = 0;
                parseGpsTime(si.time, it+1, wi.timezone);
                it += 8;
                break;
            }
        case 0x80: 
            {
                si.type = SampleInfo::None;
                si.hr = *(it+24);
                si.fix = si.sb;
                parseGpsTime(si.time, it+2, wi.timezone);
                parseGpsLocation(si.lon, it+8);
                parseGpsLocation(si.lat, it+12);
                parseGpsEle(si.ele, it+16);

                si.orientation = parse_int16(it+18);
                si.speed = parse_int16(it+20);
                si.distance = parse_int16(it+22);

                it += 25;
                break;
            }
        case 0xff: 
            {
                si.type = SampleInfo::End;
                it += 0;
                break;
            }
        default: 
            {
                assert(0 && type);
            }
    }
}


void Watch::parseLaps(WorkoutInfo& wo, WatchMemoryBlock::mem_it_t& it) {
    //now every 16 bytes is a laptime
    //1=hour 2=minutes 3=seconds 4=microseconds to be displayed as hex
    //5=average hr 6-8=blank? 9-12=lap distance 13-16=lapspeed in 100m/h


    wo.lapinfo.clear();
    time_t wo_start = mktime(&wo.start_time.time);

    int prev_milli = 0;
    time_t prev_split = 0;

    for (unsigned int lap_idx = 0; lap_idx < wo.lapcount; lap_idx++) {

        LapInfo info;

        info.lap_number = lap_idx + 1;

        // Initialise storage
        info.split = tm();
        info.split.tm_year = 70;
        info.split.tm_mday = 1;
        info.split_milli = 0;

        // questionable:
        info.split.tm_isdst = 0;

        // 1-3 time
        info.split.tm_hour = *it++;
        info.split.tm_min = *it++;
        info.split.tm_sec = *it++;

        // 4 (milli) is expected to be printed as hex. eg data 83 = 0x53 displayed
        std::ostringstream hexstream;
        hexstream << std::hex << (int)*it++;
        info.split_milli = atoi(hexstream.str().c_str());

        // Calculate lap time

        const time_t this_split = my_timegm(&info.split);
        time_t this_lap = this_split - prev_split;
        time_t this_milli = info.split_milli - prev_milli;

        if (this_milli < 0) {
            const unsigned comp = ceil(-this_milli/100.0);
            assert(comp > 0);
            this_milli += comp*100;
            this_lap -= comp;
        }
        assert(this_milli >=0);

        struct tm* gmtime_1 = gmtime(&this_lap);
        assert(gmtime_1);
        info.lap = *gmtime_1;

        info.lap_milli = this_milli;
        info.lap_seconds = (int) this_lap;

        const time_t start_t = wo_start + prev_split;
        const time_t abs_split = wo_start + this_split + 1;

        info.abs_split.time = *localtime(&abs_split);
        info.start_time.time = *localtime(&start_t);

        // 5 HR
        info.avg_hr = *it++;

        // 6-8 all zero?
        it += 3;

        // 9 lap dist m
        // 10 lap dist * 256m
        // 11-12 etc?
        info.distance = *it++;
        info.distance += *it++ << 8;
        info.distance += *it++ << 16;
        info.distance += *it++ << 24;

        // 13 lap speed, in hundreds of m/hr - divide by 10 for km/h
        info.speed = *it++;
        info.speed += *it++ << 8;
        info.speed += *it++ << 16;
        info.speed += *it++ << 24;

        info.speed /= 10.0;

        unsigned int pacemin;
        unsigned int pacesec;

    	if (info.speed > 0 && (60/info.speed) < 40) {
            pacemin = 60 / info.speed;
            pacesec = (60.0 / info.speed - pacemin) * 60;
    	}
        else {
            // The watch caps this display at 39:59
            pacemin = 39;
            pacesec = 59;
        }

        info.pace = tm();
        info.pace.tm_min = pacemin;
        info.pace.tm_sec = pacesec;
    
        wo.lapinfo.push_back(info);

        prev_split = this_split;
        prev_milli = this_milli;
    }

}


void Watch::parseWO(WatchInfo& wi, int first, int count) {

    WorkoutInfo wo;
    WatchMemoryBlock cb(first, count);
    readBlock(cb);

    unsigned profile_idx;
    int unknowns[50];
    int* punk = unknowns;

    WatchMemoryBlock::mem_it_t it = cb.memory.begin();

    // 2 [0..1]
    wo.nsamples = parse_int16_advance(it);  

    // 1 [2]
    wo.lapcount = *it++;  

    // 6 [3..8] start time
    std::vector<unsigned char> reverse_time(6);
    std::reverse_copy(it, it +6, reverse_time.begin());
    parseGpsTime(wo.start_time, reverse_time.begin(), wi.timezone);
    it += 6;

    // 3 [9..11] workout time
    std::reverse_copy(it, it +3, reverse_time.begin()+3);
    parseGpsTime(wo.workout_time, reverse_time.begin(), wi.timezone);
    it += 3;

    // 3 [12..14] ?
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;

    // 1 [15] profile idx ?
    profile_idx = *it++;

    // 4 [16..19]
    wo.total_km = parse_int32_advance(it);

    // 2 [20..21]
    wo.speed_avg = parse_int16_advance(it);

    // 2 [22..23]
    wo.speed_max = parse_int16_advance(it);

    // 4 [24..27] ???
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;

    // 28, 29, 30
    wo.hr_avg = *it++;
    wo.hr_max = *it++;
    wo.hr_min = *it++;

    // 1 [31] ???
    *punk++ = *it++;

    // 4 [32..35]
    wo.calories = parse_int32_advance(it); 

    // 3 [36..38] time below training zone
    std::reverse_copy(it, it +3, reverse_time.begin()+3);
    parseGpsTime(wo.below_zone_time, reverse_time.begin(), wi.timezone);
    it += 3;

    // 1 [39] ?
    *punk++ = *it++;

    // 3 [40..42] time in training zone
    std::reverse_copy(it, it +3, reverse_time.begin()+3);
    parseGpsTime(wo.in_zone_time, reverse_time.begin(), wi.timezone);
    it += 3;

    // 1 [43] ?
    *punk++ = *it++;

    // 3 [44..46] time above training zone
    std::reverse_copy(it, it +3, reverse_time.begin()+3);
    parseGpsTime(wo.above_zone_time, reverse_time.begin(), wi.timezone);

    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;
    *punk++ = *it++;

    //for (int* ppunk = &unknowns[0]; ppunk < punk; ppunk ++) {
    //    std::cerr << "punk " << (ppunk - unknowns) << "=" << *ppunk << std::endl;
    //} 

    it = cb.memory.begin() + 64;

    //now every 16bytes is a laptime 1=hour 2=minutes 3=seconds 4+5=microseconds 10+9 lap distance 13=lapspeed in km/h
    parseLaps(wo, it);

    if (profile_idx >= wi.profile_names.size()) {
        throw std::runtime_error("failed to read workout; illegal profile index");
    }
    wo.profile = wi.profile_names[profile_idx];
    br.onWorkout(wo);

    it = cb.memory.begin() + 0x1000;
    bool track_active = false;
    GpsTime t;
    GpsLocation lon;
    GpsLocation lat;
    GpsEle ele;
    unsigned idx_wo = 0;
    unsigned idx_track = 0;
    bool has_full_fix = false;
    time_t next_split_time;

    std::vector<LapInfo>::iterator lap_it = wo.lapinfo.begin();
    // there must be at least one lap
    assert(wo.lapinfo.begin() != wo.lapinfo.end());
    br.onLap(*lap_it);
    next_split_time = lap_it->abs_split.mktime();

    // something is wrong with nsamples - trusting "0xff" works better
    for (unsigned i =0; /*i< wo.nsamples*/;i++) {

        assert (it < cb.memory.end());
        SampleInfo si;
        parseSample(wi, si, it);
        idx_wo ++;
        idx_track++;


        if (si.type == SampleInfo::None || si.type == SampleInfo::Full || si.type == SampleInfo::HrOnly) {
            t = si.time;
        }
        else if (si.type == SampleInfo::Diff || si.type == SampleInfo::TimeOnly) {
            // special case: minute overrun. 
            // this condition is probably incorrect.
            // XXX find a proper way to fix this
            // it helps in a lot of cases
            // DST is not covered by this, is DST really a problem: to be confirmed
            if (si.time_upd.mm < t.time.tm_min) {
                t.time.tm_hour ++;
                // mktime fixes clock info, 
                // 23:50 + 1h = 24:50; mktime increments day automatically.
                t.mktime();
            }
            si.time = (t = si.time_upd);
        }
        else if (si.type == SampleInfo::End) {
            break;
        }


        bool has_position = false;
        if (si.type == SampleInfo::Full) {
            lon = si.lon;
            lat = si.lat;
            ele = si.ele;
            has_full_fix = true;
            has_position = true;
        }
        else if (si.type == SampleInfo::Diff) {
            si.lon = (lon += si.lon);
            si.lat = (lat += si.lat);
            si.ele = (ele += si.ele);
            has_position = has_full_fix;
        }
        else if (si.type == SampleInfo::None) {
            if (si.fix) {
                // not sure about this
                lon = si.lon;
                lat = si.lat;
                ele = si.ele;
            }
            has_position = has_full_fix = si.fix != 0;
        }
        else {
            // certainly not:
            // there can be a HrOnly/0x03, followed only by a Diff/0x01
            //has_position = has_full_fix = false;
        }


        if (!has_position) {
            si.fix = 0;
        }

        // split tracks when gps is lost
        if (track_active && si.type == SampleInfo::None) {
            track_active = false;
            TrackInfo i;
            br.onTrackEnd(i);
        }

        // split into laps
        const time_t sample_time = si.time.mktime();
        // sometimes, the reported times from samples don't add up to the
        // reported lap times. 
        // we just add the rest to the last lap.
        if (sample_time > next_split_time && track_active && lap_it+1 != wo.lapinfo.end()) {
            if (track_active) {
                track_active = false;
                TrackInfo i;
                br.onTrackEnd(i);
            }
            br.onLapEnd(*lap_it);
            lap_it++;
            br.onLap(*lap_it);
            next_split_time = lap_it->abs_split.mktime();
        }

        if (!track_active) {
            TrackInfo t;
            br.onTrack(t);
            track_active = true;
            idx_track = 1; // Should this be ++?
        }

        si.idx_track = idx_track;
        si.idx_wo = idx_wo;
        br.onSample(si);

    }

    if (track_active) {
        TrackInfo i;
        br.onTrackEnd(i);
    }

    br.onLapEnd(*lap_it);

    if (lap_it+1 != wo.lapinfo.end()) {
        throw std::runtime_error ("not all laps consumed");
    }
    br.onWorkoutEnd(wo);

}

void Watch::parseToc(Toc& toc, WatchMemoryBlock::mem_it_t it) {
    toc.clear();

    for (;;) {
        std::ostringstream ss;

        unsigned char cur;
        unsigned char first;
        cur = first = *it++;
        if (first == 0xff) {
            break;
        }

        ss << (int)cur;
        while (*it != 0xff) {
            cur = *it++;
            ss << "," << (int)cur;
        }

        toc.push_back(1+cur-first);
        ++it;
    }
}

void Watch::parseProfileNames(std::vector<Profile>& profile_names, WatchMemoryBlock::mem_it_t it) {
    profile_names.clear();
    // profile names are only implemented in some firmware versions;
    // or only available when configured in the watch... anyways, sometimes the profilenames are just missing
    if (*it != 0xff) {
        for (unsigned idx = 0; idx < 5; idx++, it+=10) {
            std::string name(11, '\0');
            std::copy(it, it+10, name.begin());
            // trick: take c_str() to strip leading "\0"
            profile_names.push_back(name.c_str());
        }
    }
    else {
        std::cerr << "watch does not specify profile names; using defaults" << std::endl;
        profile_names.push_back("Running");
        profile_names.push_back("Cycling");
        profile_names.push_back("Hiking");
        profile_names.push_back("Sailing");
        profile_names.push_back("Other");
    }
}

void Watch::parseBlock0() {

    WatchInfo wi;

    wi.version = device->readVersion();

    // currently disabled, https://github.com/mru00/crane_gps_watch/issues/16
    //wi.version2 = device->readVersion2();

    WatchMemoryBlock mb(0, 1);
    readBlock(mb);

    WatchMemoryBlock::mem_it_t mem_it = mb.memory.begin();

    unsigned char cs = *mem_it;
    unsigned char cs_v = *(mem_it+1);
    if ( cs != (unsigned char)(~cs_v) ) {
        throw std::runtime_error ("checksum mismatch");
    }

    parseProfileNames(wi.profile_names, mb.memory.begin() + 0x900);

    // timezones:
    // - 1:00 = 0x16
    //   0:00 = 0x18
    // + 1:00 = 0x1a
    // + 2:00 = 0x1c
    // + 2:30 = 0x1d
    wi.timezone = *(mem_it + 3);
    wi.sample_interval = *(mem_it + 14);
    wi.selected_profile = wi.profile_names[*(mem_it + 0x10+10)];

    wi.language = *(mem_it + 0x50 + 13);

    mem_it += 0x60;
    wi.firmware.resize(16, '\0');
    std::copy(mem_it, mem_it+16, wi.firmware.begin());

    mem_it = mb.memory.begin() + 0x100;
    parseToc(wi.toc, mem_it);

    br.onWatch(wi);

    int f = 1;
    for (auto t : wi.toc) {
        parseWO(wi, f, t);
        f+=t;
    }

    br.onWatchEnd(wi);
}

void Watch::readBlock(WatchMemoryBlock& b) {
    // read b.count bytes from block# b.id
    const unsigned readSize = 0x80;
    const unsigned rcount = b.blockSize / readSize;

    br.onReadBlocks(b.id, b.count);

    WatchMemoryBlock::mem_it_t mem_it = b.memory.begin();
    for (unsigned block = 0; block < b.count; block++) {
        unsigned block_start = (b.id+block)*b.blockSize;

        unsigned char* block_begin = &* mem_it;
        for (unsigned nbyte = 0; nbyte < rcount; nbyte++) {
            device->readMemory(block_start + nbyte*readSize, readSize, &*mem_it);
            mem_it += readSize;
        }
        br.onReadBlock(b.id+block, block_start, block_begin, b.blockSize);
    }

    if (0) {
        b.dump();
    }
}

void Watch::writeBlock(WatchMemoryBlock& b) {
    // read b.count bytes from block# b.id
    const unsigned readSize = 0x80;
    const unsigned rcount = b.blockSize / readSize;

    WatchMemoryBlock::mem_it_t mem_it = b.memory.begin();
    for (unsigned block = 0; block < b.count; block++) {


        unsigned block_start = (b.id+block)*b.blockSize;

        // enables clear flash, clearFlash2 fails without clearFlash1
        device->clearFlash1();

        // really clears flash - everything, also settings
        device->clearFlash2(block_start);


        for (unsigned nbyte = 0; nbyte < rcount; nbyte++) {

            // special case for write settings after flash clear:
            // only download the first 0x100 bytes, not the full segment

            if (mem_it >= b.memory.end()) return;

            device->writeMemory(block_start + nbyte*readSize, readSize, &*mem_it);
            mem_it += readSize;
        }
    }
}


int my_setenv(const char *name, const char *value, int overwrite)
{
#ifdef __MINGW32__
    //int errcode = 0;
    //if(!overwrite) {
    //    size_t envsize = 0;
    //    errcode = getenv(&envsize, NULL, 0, name);
    //    if(errcode || envsize) return errcode;
    //}
    return _putenv_s(name, value);
#else
   return setenv(name, value, overwrite);
#endif
}

int my_unsetenv(const char* name) {
#ifdef __MINGW32__
    return _putenv_s(name, "");
#else
    return unsetenv(name);
#endif
}


time_t Watch::my_timegm(struct tm *tm)
{
    assert(tm);
    time_t ret;
    char *tz = getenv("TZ");

    // setting UTC is required on windows
    my_setenv("TZ", "UTC", 1);
    tzset();
    ret = mktime(tm);
    if (tz && strlen(tz)) {
        my_setenv("TZ", tz, 1);
    }
    else {
        my_unsetenv("TZ");
    }
    tzset();

    assert (ret != (time_t)(-1));

    return ret;
}

