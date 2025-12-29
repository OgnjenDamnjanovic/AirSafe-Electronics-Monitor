use axum::routing::post;
use axum::{Json, Router, extract::State};
use chrono::{DateTime, Local, TimeZone, Utc};
use native_tls::TlsConnector;
use postgres_native_tls::MakeTlsConnector;
use rumqttc::{AsyncClient, MqttOptions, QoS};
use serde::{Deserialize, Serialize};
use std::sync::Arc;
use std::time::Duration;
use tokio_postgres::Client;
use tower_http::cors::CorsLayer;

#[derive(Serialize)]
struct DataPoint {
    x: String,
    y: f64,
}

#[derive(Serialize)]
struct Properties {
    unit: String,
}

#[derive(Serialize)]
struct Connector {
    role: String,
    title: String,
    #[serde(rename = "isTimeSeries")]
    is_time_series: bool,
    #[serde(rename = "dataPoints")]
    data_points: Vec<DataPoint>,
    properties: Properties,
}

#[derive(Deserialize)]
struct DateRangeRequest {
    #[serde(rename = "startDate")]
    start_date: String,
    #[serde(rename = "endDate")]
    end_date: Option<String>,
}

#[derive(Serialize)]
struct ApiResponse {
    connectors: Vec<Connector>,
}

struct SensorColumn<'a> {
    name: &'a str,
    unit: &'a str,
}

#[tokio::main]
async fn main() -> Result<(), Box<dyn std::error::Error>> {
    let connection_string =
        "host=localhost port=5433 user=postgres password=password dbname=postgres sslmode=disable";

    let connector = TlsConnector::builder()
        .danger_accept_invalid_certs(true)
        .build()?;
    let connector = MakeTlsConnector::new(connector);

    let (db_client, connection) = tokio_postgres::connect(connection_string, connector).await?;

    tokio::spawn(async move {
        if let Err(e) = connection.await {
            eprintln!("DB Connection error: {}", e);
        }
    });

    println!("Povezan na TimescaleDB");

    let db_client = Arc::new(db_client);
    let db_client_mqtt = Arc::clone(&db_client);

    tokio::spawn(async move {
        mqtt_listener(db_client_mqtt).await;
    });
    let app = Router::new()
        .route("/dust", post(get_dust_readings))
        .route("/temp", post(get_temp_readings))
        .route("/lid", post(get_lid_readings))
        .route("/humPressure", post(get_hum_pressure_readings))
        .layer(CorsLayer::permissive())
        .with_state(db_client);

    let listener = tokio::net::TcpListener::bind("0.0.0.0:3000").await?;
    println!("API server pokrenut na http://localhost:3000");
    println!("Endpoint: GET http://localhost:3000/dust");

    axum::serve(listener, app).await?;

    Ok(())
}

async fn get_sensor_readings(
    db_client: Arc<Client>,
    request: DateRangeRequest,
    sensor_columns: Vec<SensorColumn<'_>>,
) -> Json<ApiResponse> {
    let start_date =
        chrono::NaiveDateTime::parse_from_str(&request.start_date, "%Y-%m-%dT%H:%M:%S")
            .map(|ndt| Local.from_local_datetime(&ndt).unwrap().with_timezone(&Utc))
            .unwrap_or_else(|_| Utc::now());

    let end_date = match request.end_date {
        Some(date_str) => chrono::NaiveDateTime::parse_from_str(&date_str, "%Y-%m-%dT%H:%M:%S")
            .map(|ndt| Local.from_local_datetime(&ndt).unwrap().with_timezone(&Utc))
            .unwrap_or_else(|_| Utc::now()),
        None => Utc::now(),
    };

    println!("Querying from {} to {}", start_date, end_date);

    let mut connectors = Vec::new();

    for col in sensor_columns {
        let query = if col.name.to_string() == "lid".to_string() {
            format!(
                "SELECT time_bucket('10 seconds', timestamp) AS bucket, 
                        (CASE WHEN AVG(CASE WHEN {} THEN 1 ELSE 0 END) >= 0.5 THEN 1 ELSE 0 END)::DOUBLE PRECISION AS avg_val
                 FROM sensor_data 
                 WHERE timestamp >= $1 AND timestamp <= $2 
                 GROUP BY bucket
                 ORDER BY bucket ASC",
                col.name
            )
        } else {
            format!(
                "SELECT time_bucket('10 seconds', timestamp) AS bucket, AVG({}::DOUBLE PRECISION) AS avg_val
                 FROM sensor_data 
                 WHERE timestamp >= $1 AND timestamp <= $2 
                 GROUP BY bucket
                 ORDER BY bucket ASC",
                col.name
            )
        };

        println!("Executing query for {}: {}", col.name, query);

        let rows = db_client
            .query(&query, &[&start_date, &end_date])
            .await
            .unwrap_or_default();

        let data_points: Vec<DataPoint> = rows
            .iter()
            .map(|row| {
                let bucket: DateTime<Utc> = row.get(0);

                let value: f64 = row.get(1);
                DataPoint {
                    x: bucket.to_rfc3339(),
                    y: value,
                }
            })
            .collect();

        connectors.push(Connector {
            role: "Value".to_string(),
            title: col.name.to_string(),
            is_time_series: true,
            data_points,
            properties: Properties {
                unit: col.unit.to_string(),
            },
        });
    }

    println!("Found {} connectors with data", connectors.len());

    let response = ApiResponse { connectors };

    Json(response)
}

async fn get_dust_readings(
    State(db_client): State<Arc<Client>>,
    Json(request): Json<DateRangeRequest>,
) -> Json<ApiResponse> {
    get_sensor_readings(
        db_client,
        request,
        vec![SensorColumn {
            name: "dust",
            unit: "ug/m3",
        }],
    )
    .await
}

async fn get_temp_readings(
    State(db_client): State<Arc<Client>>,
    Json(request): Json<DateRangeRequest>,
) -> Json<ApiResponse> {
    get_sensor_readings(
        db_client,
        request,
        vec![SensorColumn {
            name: "temp",
            unit: "C",
        }],
    )
    .await
}

async fn get_lid_readings(
    State(db_client): State<Arc<Client>>,
    Json(request): Json<DateRangeRequest>,
) -> Json<ApiResponse> {
    get_sensor_readings(
        db_client,
        request,
        vec![SensorColumn {
            name: "lid",
            unit: "",
        }],
    )
    .await
}

async fn get_hum_pressure_readings(
    State(db_client): State<Arc<Client>>,
    Json(request): Json<DateRangeRequest>,
) -> Json<ApiResponse> {
    get_sensor_readings(
        db_client,
        request,
        vec![
            SensorColumn {
                name: "humidity",
                unit: "g/m3",
            },
            SensorColumn {
                name: "pressure",
                unit: "hPa",
            },
        ],
    )
    .await
}

async fn mqtt_listener(db_client: Arc<Client>) {
    // Podešavanje MQTT
    let mut mqttoptions = MqttOptions::new("rust_client", "broker.hivemq.com", 1883);
    mqttoptions.set_keep_alive(Duration::from_secs(5));

    let (client, mut eventloop) = AsyncClient::new(mqttoptions, 10);

    loop {
        match client.subscribe("test/nignite-o", QoS::AtMostOnce).await {
            Ok(_) => {
                println!("Waiting for HiveMQ");
                break;
            }
            Err(e) => {
                eprintln!("MQTT subscribe greska: {}", e);
                tokio::time::sleep(Duration::from_secs(2)).await;
            }
        }
    }
    loop {
        match eventloop.poll().await {
            Ok(rumqttc::Event::Incoming(rumqttc::Packet::Publish(p))) => {
                let payload = String::from_utf8_lossy(&p.payload);
                println!("Primljena poruka: {}", payload);

                // Parsiranje formata: unix_timestamp,dust,temp,humidity,pressure,lid
                let parts: Vec<&str> = payload.trim().split(',').collect();

                if parts.len() == 6 {
                    match (
                        parts[0].parse::<i64>(),
                        parts[1].parse::<f64>(),
                        parts[2].parse::<i32>(),
                        parts[3].parse::<f64>(),
                        parts[4].parse::<i32>(),
                        parts[5].parse::<i32>(),
                    ) {
                        (
                            Ok(unix_ts),
                            Ok(dust),
                            Ok(temp),
                            Ok(humidity),
                            Ok(pressure),
                            Ok(lid_val),
                        ) => {
                            let timestamp =
                                DateTime::from_timestamp(unix_ts, 0).unwrap_or_else(|| Utc::now());
                            let lid = lid_val != 0;

                            match db_client
                                .execute(
                                    "INSERT INTO sensor_data (timestamp, dust, temp, humidity, pressure, lid) 
                                     VALUES ($1, $2, $3, $4, $5, $6)",
                                    &[&timestamp, &dust, &temp, &humidity, &pressure, &lid],
                                )
                                .await
                            {
                                Ok(_) => println!("Podaci upisani: dust={}, temp={}, humidity={}, pressure={}, lid={}", 
                                    dust, temp, humidity, pressure, lid),
                                Err(e) => eprintln!("Greska pri upisu: {}", e),
                            }
                        }
                        _ => eprintln!("Greska pri parsiranju vrednosti: {}", payload),
                    }
                } else {
                    eprintln!(
                        "Neispravan format poruke : {}",
                        payload
                    );
                }
                println!("---");
            }
            Ok(_) => {}
            Err(e) => {
                eprintln!("MQTT greska: {:?}", e);
                tokio::time::sleep(Duration::from_secs(1)).await;
            }
        }
    }
}
