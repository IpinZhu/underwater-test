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
fn reference_crc_and_vector_units_match_python_decoder() {
    assert_eq!(crc32(b"123456789"), 0xcbf43926);
    let log = make_page(1, 7, 1, &vector(1, 12345, [16384, -16384, 0]), 1);
    let view = decode(&log, 997.0, None).unwrap();
    assert_eq!(view.selected_session, Some(7));
    assert_eq!(view.record_count, 1);
    let row = &view.preview[0];
    assert_eq!(row.raw_x, Some(16384));
    assert_eq!(row.x, Some(12.0));
    assert_eq!(row.y, Some(-12.0));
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
fn pressure_compensation_and_depth_match_reference() {
    let c = [0, 32768, 16384, 16000, 12000, 30000, 28000, 0];
    assert_eq!(pressure(&c, 4194304, 7680000), (1310720.0, 20.0));
    assert_eq!(pressure(&c, 4194304, 6500000), (1270200.0, -24.24));
    assert_eq!(pressure(&c, 4194304, 7500000), (1303960.0, 13.89));
    assert_eq!(pressure(&c, 4194304, 8500000), (1342570.0, 47.28));
    let mut log = metadata(1, 24, 2000).to_vec();
    log.extend(make_page(1, 1, 1, &pressure_record(4194304, 7680000), 1));
    let view = decode(&log, 997.0, None).unwrap();
    let row = &view.preview[0];
    assert_eq!(row.d1, Some(4194304));
    assert_eq!(row.d2, Some(7680000));
    assert_eq!(row.pressure_pa, Some(1310720.0));
    assert_eq!(row.temperature_c, Some(20.0));
    assert!((row.depth_m.unwrap() - (1310720.0 - 101325.0) / (997.0 * 9.80665)).abs() < 1e-9);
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
    let log = make_page(1, 1, 0, &records, 2);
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
