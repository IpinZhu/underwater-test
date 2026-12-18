use super::*;

fn vector(kind: u8, time_us: u32, xyz: [i16; 3]) -> [u8; 12] {
    let mut record = [0u8; 12];
    record[0] = kind;
    record[1] = 5;
    record[2..6].copy_from_slice(&time_us.to_le_bytes());
    for (i, value) in xyz.into_iter().enumerate() {
        record[6 + i * 2..8 + i * 2].copy_from_slice(&value.to_le_bytes());
    }
    record
}

fn metadata(session: u32, acceleration_range: u16, gyro_range: u16) -> [u8; 256] {
    let mut payload = [0u8; 64];
    payload[..8].copy_from_slice(b"UWCFG001");
    payload[16..18].copy_from_slice(&acceleration_range.to_le_bytes());
    payload[18..20].copy_from_slice(&gyro_range.to_le_bytes());
    payload[20..24].copy_from_slice(&101325i32.to_le_bytes());
    for (i, value) in [0u16, 32768, 16384, 16000, 12000, 30000, 28000, 0]
        .into_iter()
        .enumerate()
    {
        payload[28 + 2 * i..30 + 2 * i].copy_from_slice(&value.to_le_bytes());
    }
    make_page(0, session, 0, &payload, 0)
}

fn metadata_v2(session: u32, utc_ms: u64, valid: u8) -> [u8; 256] {
    let mut page = metadata(session, 24, 2000);
    page[20..28].copy_from_slice(b"UWCFG002");
    page[72..80].copy_from_slice(&utc_ms.to_le_bytes());
    page[80] = valid;
    let checksum = crc32(&page[..248]);
    page[248..252].copy_from_slice(&checksum.to_le_bytes());
    page
}

fn pressure_record(d1: u32, d2: u32) -> [u8; 12] {
    let mut record = [0u8; 12];
    record[0] = 4;
    record[1] = 1;
    record[2..6].copy_from_slice(&100u32.to_le_bytes());
    record[6..9].copy_from_slice(&d1.to_le_bytes()[..3]);
    record[9..12].copy_from_slice(&d2.to_le_bytes()[..3]);
    record
}

#[test]
fn missing_metadata_preserves_raw_vector_without_units() {
    assert_eq!(crc32(b"123456789"), 0xcbf43926);
    let log = make_page(1, 7, 1, &vector(1, 12345, [16384, -16384, 0]), 1);
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.selected_session, Some(7));
    assert_eq!(view.record_count, 1);
    let row = &view.preview[0];
    assert_eq!(row.raw_x, Some(16384));
    assert_eq!(row.x, None);
    assert_eq!(row.raw_y, Some(-16384));
    assert_eq!(row.units, None);
    assert_eq!(row.time_us, 12345);
    assert!(view.warnings.iter().any(|w| w.contains("缺少")));
}

#[test]
fn metadata_controls_imu_ranges_without_changing_raw_values() {
    let mut log = metadata(1, 6, 500).to_vec();
    let records = [vector(1, 0, [16384, 1, 2]), vector(2, 0, [16384, 3, 4])].concat();
    log.extend(make_page(1, 1, 1, &records, 2));
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.preview[0].x, Some(3.0));
    assert_eq!(view.preview[1].x, Some(250.0));
    assert_eq!(view.preview[0].raw_x, Some(16384));
}

#[test]
fn mixed_24g_and_16g_sessions_use_their_own_range_in_all_consumers() {
    let mut log = metadata(1, 24, 2000).to_vec();
    let records = [
        vector(1, 12345, [16384, -16384, 0]),
        vector(2, 12345, [16384, 0, 0]),
    ]
    .concat();
    log.extend(make_page(1, 1, 1, &records, 2));
    let mut current = metadata_v2(2, 1793059200000, 1);
    current[36..38].copy_from_slice(&16u16.to_le_bytes());
    let checksum = crc32(&current[..248]);
    current[248..252].copy_from_slice(&checksum.to_le_bytes());
    log.extend(current);
    log.extend(make_page(1, 2, 3, &records, 2));
    for (session, range, scaled) in [(1, 24, 12.0), (2, 16, 8.0)] {
        let view = decode(&log, 997.0, Some(session)).unwrap();
        assert_eq!(view.preview[0].raw_x, Some(16384));
        assert_eq!(view.preview[0].x, Some(scaled));
        assert_eq!(view.preview[1].x, Some(1000.0));
        let series = view
            .series
            .iter()
            .find(|s| s.key == "acceleration.x")
            .unwrap();
        assert_eq!(series.points[0].value, scaled);
        let mut csv = Vec::new();
        write_csv(&log, 997.0, Some(session), &mut csv).unwrap();
        let csv = String::from_utf8(csv).unwrap();
        assert!(csv.contains(&format!(",16384,-16384,0,{scaled},-{scaled},0,g,")));
        let packet = analysis_packet(&log, session).unwrap();
        let (header, samples_offset) = packet_header(&packet);
        assert_eq!(header["accelerationRange"], range);
        assert_eq!(header["unknownUnits"], 0);
        assert_eq!(
            f32::from_le_bytes(
                packet[samples_offset + 8..samples_offset + 12]
                    .try_into()
                    .unwrap()
            ),
            scaled as f32
        );
    }
}

#[test]
fn pressure_compensation_and_depth_match_reference() {
    // Official TE Connectivity MS5837-02BA01 datasheet calculation example.
    let ds = [0, 46372, 43981, 29059, 27842, 31553, 28165, 0];
    assert_eq!(pressure(&ds, 6465444, 8077636), (110002.0, 20.0));

    let c = [0, 32768, 16384, 16000, 12000, 30000, 28000, 0];
    assert_eq!(pressure(&c, 4194304, 7680000), (65536.0, 20.0));
    assert_eq!(pressure(&c, 4194304, 6500000), (63255.0, -23.83));
    assert_eq!(pressure(&c, 4194304, 7500000), (65191.0, 13.90));
    assert_eq!(pressure(&c, 4194304, 8500000), (67100.0, 47.37));
    let mut log = metadata(1, 24, 2000).to_vec();
    log.extend(make_page(1, 1, 1, &pressure_record(5_600_000, 7680000), 1));
    let view = decode(&log, 997.0, None).unwrap();
    let row = &view.preview[0];
    assert_eq!(row.d1, Some(5_600_000));
    assert_eq!(row.d2, Some(7680000));
    assert_eq!(row.pressure_pa, Some(109464.0));
    assert_eq!(row.temperature_c, Some(20.0));
    assert!((row.depth_m.unwrap() - (109464.0 - 101325.0) / (997.0 * 9.80665)).abs() < 1e-9);
    let lower_density = decode(&log, 900.0, None).unwrap();
    assert!(lower_density.preview[0].depth_m.unwrap() > row.depth_m.unwrap());
}

#[test]
fn pressure_without_usable_calibration_remains_raw() {
    let log = make_page(1, 1, 0, &pressure_record(1, 2), 1);
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.preview[0].d1, Some(1));
    assert_eq!(view.preview[0].d2, Some(2));
    assert_eq!(view.preview[0].pressure_pa, None);
    assert!(view.series.is_empty());
    assert!(view.warnings.iter().any(|w| w.contains("校准")));
}

#[test]
fn unsupported_metadata_does_not_invent_vector_scaling() {
    let mut log = make_page(0, 1, 0, b"UWCFG002", 0).to_vec();
    log.extend(make_page(1, 1, 1, &vector(1, 1, [2, 3, 4]), 1));
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.preview[0].raw_x, Some(2));
    assert_eq!(view.preview[0].x, None);
    assert!(view.series.is_empty());
    assert!(view.warnings.iter().any(|w| w.contains("不受支持")));
    let mut log = metadata(1, 99, 2000).to_vec();
    log.extend(make_page(1, 1, 1, &vector(1, 1, [2, 3, 4]), 1));
    assert!(decode(&log, 997.0, None).unwrap().preview[0].x.is_none());
}

#[test]
fn malformed_crc_lengths_versions_and_partial_pages_are_reported() {
    let clean = make_page(1, 1, 0, &vector(1, 1, [1, 2, 3]), 1);
    let mut bad_crc = clean;
    bad_crc[28] ^= 1;
    let mut bad_length = clean;
    bad_length[16..18].copy_from_slice(&13u16.to_le_bytes());
    let crc = crc32(&bad_length[..248]);
    bad_length[248..252].copy_from_slice(&crc.to_le_bytes());
    let mut bad_version = clean;
    bad_version[4] = 2;
    let mut log = [
        clean.as_slice(),
        &bad_crc,
        &bad_length,
        &bad_version,
        &[0xff; 256],
    ]
    .concat();
    log.extend([0xff; 16]);
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.valid_pages, 1);
    assert_eq!(view.rejected_pages, 4);
    assert_eq!(view.record_count, 1);
    assert!(view.warnings.iter().any(|w| w.contains("截断")));
}

#[test]
fn session_selection_never_merges_relative_time_axes() {
    let log = [
        make_page(1, 8, 0, &vector(1, 100, [1, 2, 3]), 1),
        make_page(1, 3, 1, &vector(1, 100, [4, 5, 6]), 1),
    ]
    .concat();
    let first = decode(&log, 997.0, None).unwrap();
    assert_eq!(first.sessions, [8, 3]);
    assert_eq!(first.selected_session, Some(8));
    assert_eq!(first.record_count, 1);
    assert_eq!(first.preview[0].raw_x, Some(1));
    let second = decode(&log, 997.0, Some(3)).unwrap();
    assert_eq!(second.preview[0].raw_x, Some(4));
    assert!(decode(&log, 997.0, Some(99)).is_err());
    assert!(first.warnings.iter().any(|w| w.contains("多个会话")));
}

#[test]
fn csv_has_bom_exact_columns_and_preserves_all_rows() {
    let log = demo_log();
    let view = decode(&log, 997.0, Some(2)).unwrap();
    assert_eq!(view.record_count, 3600);
    assert_eq!(view.preview.len(), 200);
    let mut csv = Vec::new();
    write_csv(&log, 997.0, Some(2), &mut csv).unwrap();
    assert!(csv.starts_with(b"\xef\xbb\xbf"));
    let csv = String::from_utf8(csv).unwrap();
    let lines: Vec<_> = csv.lines().collect();
    assert_eq!(lines.len(), 3601);
    assert_eq!(lines[0].trim_start_matches('\u{feff}'), "session,type,time_us,flags,raw_x,raw_y,raw_z,x,y,z,units,d1,d2,pressure_pa,temperature_c,depth_m,utc_ms,utc_iso");
    assert!(lines[1..].iter().all(|l| l.starts_with("2,")));
    assert!(lines[1..].iter().all(|l| l.split(',').count() == 18));
    assert!(lines[1].ends_with(",1793059200000,2026-10-27T00:00:00.000Z"));
    assert!(lines.iter().any(|l| l.contains(",pressure,")));
}

#[test]
fn downsampling_keeps_extrema_and_does_not_modify_csv_or_preview() {
    let mut log = metadata(1, 24, 2000).to_vec();
    let mut payload = Vec::new();
    for i in 0..10_000u32 {
        let value = if i == 1234 {
            32767
        } else if i == 8765 {
            -32768
        } else {
            0
        };
        payload.extend(vector(1, i * 625, [value, 0, 1365]));
        if payload.len() == 19 * 12 {
            log.extend(make_page(1, 1, 0, &payload, 19));
            payload.clear();
        }
    }
    if !payload.is_empty() {
        log.extend(make_page(1, 1, 0, &payload, (payload.len() / 12) as u16));
    }
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.record_count, 10_000);
    assert_eq!(view.preview.len(), 200);
    for series in &view.series {
        assert!(series.points.len() <= MAX_POINTS);
        assert_eq!(series.points.first().unwrap().time, 0.0);
        assert_eq!(
            series.points.last().unwrap().time,
            9999.0 * 625.0 / 1_000_000.0
        );
    }
    let x = view
        .series
        .iter()
        .find(|s| s.key == "acceleration.x")
        .unwrap();
    assert!(x.points.iter().any(|p| p.value == 32767.0 * 24.0 / 32768.0));
    assert!(x.points.iter().any(|p| p.value == -24.0));
    let mut csv = Vec::new();
    write_csv(&log, 997.0, None, &mut csv).unwrap();
    let csv = String::from_utf8(csv).unwrap();
    assert_eq!(csv.lines().count(), 10_001);
    assert!(csv.contains(",32767,0,1365,"));
    assert!(csv.contains(",-32768,0,1365,"));
}

#[test]
fn invalid_time_and_unknown_records_are_preserved_with_warning() {
    let records = [
        vector(1, u32::MAX - 100, [1, 2, 3]),
        vector(99, 10, [7, 8, 9]),
    ]
    .concat();
    let mut log = metadata(1, 24, 2000).to_vec();
    log.extend(make_page(1, 1, 1, &records, 2));
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.preview[0].time_us, u32::MAX - 100);
    assert_eq!(view.preview[1].kind, "unknown_99");
    assert_eq!(view.preview[1].raw_z, Some(9));
    assert!(view
        .series
        .iter()
        .any(|s| s.points.iter().any(|p| p.time > 4200.0)));
    assert!(view.warnings.iter().any(|w| w.contains("下溢")));
    assert!(view.warnings.iter().any(|w| w.contains("未知")));
    let mut csv = Vec::new();
    write_csv(&log, 997.0, None, &mut csv).unwrap();
    let csv = String::from_utf8(csv).unwrap();
    assert!(csv.contains(&(u32::MAX - 100).to_string()));
    assert!(csv.contains("unknown_99"));
}

#[test]
fn demo_contains_two_valid_complete_sessions_and_all_channels() {
    let view = decode(&demo_log(), 997.0, None).unwrap();
    assert_eq!(view.sessions, [1, 2]);
    assert_eq!(view.record_count, 3600);
    assert_eq!(view.rejected_pages, 0);
    assert_eq!(view.series.len(), 16);
    assert_eq!(view.utc_start_ms, None);
    let newer = decode(&demo_log(), 997.0, Some(2)).unwrap();
    assert_eq!(newer.utc_start_ms, Some(1_793_059_200_000));
    assert_eq!(newer.preview[0].utc_ms, newer.utc_start_ms);
    assert!(view.warnings.iter().any(|w| w.contains("未校准 UTC")));
    assert!(view.series.iter().any(|s| s.key == "pressure.depth_m"));
    assert!(view.series.iter().any(|s| s.key == "diagnostics.z"));
}

#[test]
fn calibrated_utc_stays_with_its_session_and_preserves_relative_time() {
    let mut log = metadata(1, 24, 2000).to_vec();
    log.extend(make_page(1, 1, 1, &vector(1, 1_234_567, [1, 2, 3]), 1));
    log.extend(metadata_v2(2, 1_793_059_200_123, 1));
    log.extend(make_page(1, 2, 3, &vector(1, 1_234_567, [4, 5, 6]), 1));
    let old = decode(&log, 997.0, Some(1)).unwrap();
    assert_eq!(old.utc_start_ms, None);
    assert_eq!(old.preview[0].utc_ms, None);
    assert_eq!(old.preview[0].time_us, 1_234_567);
    let current = decode(&log, 997.0, Some(2)).unwrap();
    assert_eq!(current.utc_start_ms, Some(1_793_059_200_123));
    assert_eq!(current.preview[0].utc_ms, Some(1_793_059_201_357));
    assert_eq!(current.preview[0].time_us, 1_234_567);
    assert_eq!(current.series[0].points[0].time, 1.234567);
    let mut csv = Vec::new();
    write_csv(&log, 997.0, Some(2), &mut csv).unwrap();
    let csv = String::from_utf8(csv).unwrap();
    assert!(csv.contains("1.234567") || csv.contains(",1234567,"));
    assert!(csv.contains("1793059201357,2026-10-27T00:00:01.357Z"));
    let mut legacy_csv = Vec::new();
    write_csv(&log, 997.0, Some(1), &mut legacy_csv).unwrap();
    assert!(String::from_utf8(legacy_csv)
        .unwrap()
        .lines()
        .nth(1)
        .unwrap()
        .ends_with(",,"));
}

#[test]
fn invalid_utc_flags_bounds_and_conflicts_do_not_invent_absolute_time() {
    for (epoch, flag) in [
        (0, 0),
        (1_793_059_200_123, 0),
        (1_793_059_200_123, 2),
        (MIN_UTC_MS - 1, 1),
        (MAX_UTC_MS, 1),
    ] {
        let mut log = metadata_v2(1, epoch, flag).to_vec();
        log.extend(make_page(1, 1, 1, &vector(1, 50_000, [1, 2, 3]), 1));
        let view = decode(&log, 997.0, None).unwrap();
        assert_eq!(view.utc_start_ms, None);
        assert_eq!(view.preview[0].utc_ms, None);
        assert!(view.warnings.iter().any(|w| w.contains("未校准 UTC")));
    }
    for epoch in [MIN_UTC_MS, MAX_UTC_MS - 1] {
        let mut log = metadata_v2(1, epoch, 1).to_vec();
        log.extend(make_page(1, 1, 1, &vector(1, 0, [1, 2, 3]), 1));
        let view = decode(&log, 997.0, None).unwrap();
        assert_eq!(view.utc_start_ms, Some(epoch));
        assert_eq!(view.preview[0].utc_ms, Some(epoch));
    }
    let mut conflicting = metadata_v2(1, MIN_UTC_MS, 1).to_vec();
    conflicting.extend(metadata_v2(1, MIN_UTC_MS + 1000, 1));
    conflicting.extend(make_page(1, 1, 2, &vector(1, 50_000, [1, 2, 3]), 1));
    let view = decode(&conflicting, 997.0, None).unwrap();
    assert_eq!(view.utc_start_ms, None);
    assert_eq!(view.preview[0].utc_ms, None);
    assert!(view.warnings.iter().any(|w| w.contains("冲突")));
    let mut broken = metadata_v2(1, MIN_UTC_MS, 1);
    broken[80] = 0;
    let mut log = broken.to_vec();
    log.extend(make_page(1, 1, 1, &vector(1, 50_000, [1, 2, 3]), 1));
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.utc_start_ms, None);
    assert_eq!(view.rejected_pages, 1);
}

#[test]
fn anomalous_relative_time_keeps_raw_but_never_fabricates_utc() {
    let mut log = metadata_v2(1, MIN_UTC_MS, 1).to_vec();
    log.extend(make_page(
        1,
        1,
        1,
        &[
            vector(1, u32::MAX - 100, [1, 2, 3]),
            vector(1, 12_345, [4, 5, 6]),
        ]
        .concat(),
        2,
    ));
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.preview[0].time_us, u32::MAX - 100);
    assert_eq!(view.preview[0].utc_ms, None);
    assert_eq!(view.preview[1].utc_ms, Some(MIN_UTC_MS + 12));
    assert!(view.warnings.iter().any(|w| w.contains("下溢")));
    let mut csv = Vec::new();
    write_csv(&log, 997.0, None, &mut csv).unwrap();
    let text = String::from_utf8(csv).unwrap();
    assert!(text
        .lines()
        .nth(1)
        .unwrap()
        .contains(&format!(",{},", u32::MAX - 100)));
    assert!(text.lines().nth(1).unwrap().ends_with(",,"));
}

#[test]
fn utc_calendar_conversion_handles_leap_and_century_boundaries() {
    assert_eq!(utc_iso(1_577_836_800_000), "2020-01-01T00:00:00.000Z");
    assert_eq!(utc_iso(1_583_020_799_999), "2020-02-29T23:59:59.999Z");
    assert_eq!(utc_iso(4_102_444_799_999), "2099-12-31T23:59:59.999Z");
}

#[test]
fn input_and_writer_boundaries_are_validated() {
    for density in [0.0, -1.0, f64::NAN, f64::INFINITY, 2000.01] {
        assert!(decode(&[], density, None).is_err());
        assert!(write_csv(&[], density, None, Vec::new()).is_err());
    }
    assert!(decode(&[], 1.0, None).is_ok());
    assert!(decode(&[], 2000.0, None).is_ok());
    assert!(decode(&vec![0xff; MAX_LOG_BYTES + 1], 997.0, None).is_err());
    struct FailingWriter;
    impl Write for FailingWriter {
        fn write(&mut self, _: &[u8]) -> std::io::Result<usize> {
            Err(std::io::Error::other("disk full"))
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }
    assert!(write_csv(&demo_log(), 997.0, None, FailingWriter)
        .unwrap_err()
        .contains("disk full"));
}

#[test]
fn warnings_are_bounded_and_conflicting_metadata_disables_calibration() {
    let mut log = Vec::new();
    for _ in 0..100 {
        log.extend([0u8; 256]);
    }
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.rejected_pages, 100);
    assert!(view.warnings.len() <= WARNING_LIMIT + 1);
    let mut log = [metadata(1, 24, 2000), metadata(1, 6, 2000)].concat();
    log.extend(make_page(1, 1, 1, &vector(1, 10, [32767, 1, 2]), 1));
    let view = decode(&log, 997.0, None).unwrap();
    assert!(view.preview[0].x.is_none());
    assert!(view.warnings.iter().any(|w| w.contains("冲突")));
}

fn packet_header(packet: &[u8]) -> (serde_json::Value, usize) {
    assert_eq!(&packet[..4], b"UWAI");
    assert_eq!(u32_at(packet, 4), 1);
    let len = u32_at(packet, 8) as usize;
    let header = serde_json::from_slice(&packet[16..16 + len]).unwrap();
    assert_eq!(packet.len(), 16 + len + u32_at(packet, 12) as usize * 20);
    (header, 16 + len)
}

#[test]
fn analysis_packet_preserves_all_samples_and_metadata_without_plot_decimation() {
    let mut bytes = metadata_v2(1, 1_793_059_200_000, 1).to_vec();
    let mut records = Vec::new();
    for i in 0..5000u32 {
        records.extend(vector(2, i * 1000, [i as i16, -2, 3]));
    }
    for (i, payload) in records.chunks(19 * 12).enumerate() {
        bytes.extend(make_page(
            1,
            1,
            i as u32 + 1,
            payload,
            (payload.len() / 12) as u16,
        ));
    }
    let view = decode(&bytes, 997.0, Some(1)).unwrap();
    assert!(view.series[0].points.len() <= 2000);
    assert!(view.preview.len() <= 200);
    let packet = analysis_packet(&bytes, 1).unwrap();
    let (header, start) = packet_header(&packet);
    assert_eq!(header["counts"], serde_json::json!([0, 5000, 0]));
    assert_eq!(header["utcStartMs"], 1_793_059_200_000u64);
    assert_eq!(header["sourceCrc32"], format!("{:08x}", crc32(&bytes)));
    assert_eq!(u32_at(&packet, 12), 5000);
    assert_eq!(packet[start], 2);
    assert_eq!(packet[start + 1], 5);
    let end = start + 4999 * 20;
    assert_eq!(u32_at(&packet, end + 4), 4_999_000);
    let value = f32::from_le_bytes(packet[end + 8..end + 12].try_into().unwrap());
    assert!((value - 4999.0 * 2000.0 / 32768.0).abs() < 0.001);
}

#[test]
fn analysis_packet_isolates_sessions_and_excludes_abnormal_times_without_changing_raw_csv() {
    let mut bytes = metadata(1, 24, 2000).to_vec();
    let samples = [
        vector(1, 0, [0, 0, 1365]),
        vector(3, 700_000_000, [1, 2, 3]),
    ]
    .concat();
    bytes.extend(make_page(1, 1, 1, &samples, 2));
    bytes.extend(metadata(2, 24, 2000));
    bytes.extend(make_page(1, 2, 1, &vector(2, 0, [100, 0, 0]), 1));
    let before = bytes.clone();
    let packet = analysis_packet(&bytes, 1).unwrap();
    let (header, _) = packet_header(&packet);
    assert_eq!(header["session"], 1);
    assert_eq!(header["counts"], serde_json::json!([1, 0, 0]));
    assert_eq!(header["invalidTime"], 1);
    let mut csv = Vec::new();
    write_csv(&bytes, 997.0, Some(1), &mut csv).unwrap();
    assert!(String::from_utf8(csv).unwrap().contains("700000000"));
    assert_eq!(bytes, before);
    assert!(analysis_packet(&bytes, 99).is_err());
}

#[test]
fn analysis_packet_does_not_guess_unknown_imu_units() {
    let samples = [
        vector(1, 0, [1, 2, 3]),
        vector(2, 1, [1, 2, 3]),
        vector(3, 2, [1, 2, 3]),
    ]
    .concat();
    let bytes = make_page(1, 1, 1, &samples, 3);
    let (header, _) = packet_header(&analysis_packet(&bytes, 1).unwrap());
    assert_eq!(header["counts"], serde_json::json!([0, 0, 1]));
    assert_eq!(header["unknownUnits"], 2);
}

#[test]
fn index_sessions_tracks_ranges_records_utc_and_completeness() {
    let demo = demo_log();
    let indexed = index_sessions(&demo);
    assert_eq!(indexed.len(), 2);
    assert_eq!(indexed[0].id, 1);
    assert_eq!(indexed[0].start, 0);
    assert_eq!(indexed[0].records, 3600);
    assert!(indexed[0].complete);
    assert_eq!(indexed[0].utc_ms, None);
    assert_eq!(indexed[1].id, 2);
    assert_eq!(indexed[1].start, indexed[0].end);
    assert_eq!(indexed[1].end, demo.len() as u32);
    assert_eq!(indexed[1].records, 3600);
    assert!(indexed[1].complete);
    assert_eq!(indexed[1].utc_ms, Some(1_793_059_200_000));

    // Incomplete session followed by a corrupt page and another session.
    let mut mixed = metadata(1, 16, 2000).to_vec();
    mixed.extend(make_page(1, 1, 1, &vector(1, 1000, [1, 2, 3]), 1));
    mixed.extend([0x55; PAGE_SIZE]); // corrupt page
    mixed.extend(metadata_v2(2, MIN_UTC_MS, 1));
    mixed.extend(make_page(1, 2, 2, &vector(2, 2000, [4, 5, 6]), 1));
    mixed.extend(make_page(2, 2, 3, &[0u8; 8], 0));
    let parsed = index_sessions(&mixed);
    assert_eq!(parsed.len(), 2);
    assert_eq!(parsed[0].start, 0);
    assert_eq!(parsed[0].end, 512);
    assert!(!parsed[0].complete);
    assert_eq!(parsed[1].start, 768);
    assert_eq!(parsed[1].end, 1536);
    assert!(parsed[1].complete);
    assert_eq!(parsed[1].utc_ms, Some(MIN_UTC_MS));
}

#[test]
fn depth_series_preserves_full_valid_pressure_points_and_filters_invalid_records() {
    let mut bytes = metadata(1, 16, 2000).to_vec();
    let mut overflow_pressure = pressure_record(5_600_000, 7_680_000);
    overflow_pressure[2..6].copy_from_slice(&700_000_000u32.to_le_bytes());
    let mut p2 = pressure_record(5_920_000, 7_680_000);
    p2[2..6].copy_from_slice(&500_000u32.to_le_bytes());
    let invalid_zero = pressure_record(0, 7_680_000);
    let records = [
        p2,
        pressure_record(5_600_000, 7_680_000),
        overflow_pressure,
        invalid_zero,
    ]
    .concat();
    bytes.extend(make_page(1, 1, 1, &records, 4));
    let series = depth_series(&bytes, 997.0, 1).unwrap();
    assert_eq!(series.session, 1);
    assert_eq!(series.surface_pa, Some(101325));
    assert_eq!(series.invalid_time, 1);
    assert_eq!(series.invalid_pressure, 1);
    assert_eq!(series.points.len(), 2);
    assert!(series.points[0].time < series.points[1].time);
    assert!(series.points[1].depth_m > series.points[0].depth_m);

    let denser = depth_series(&bytes, 1025.0, 1).unwrap();
    assert!(denser.points[1].depth_m.abs() < series.points[1].depth_m.abs());
}
