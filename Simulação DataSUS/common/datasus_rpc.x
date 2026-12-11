struct datasus_register_request {
    unsigned int operation_id;
    unsigned hyper user_id;
    unsigned int serving_municipality;
    unsigned int service_type;
    unsigned int crc32;
};

struct datasus_status_request {
    unsigned int municipality_id;
    unsigned int operation_id;
    unsigned int crc32;
};

struct datasus_allocation_request {
    unsigned hyper cycle_id;
    unsigned int municipality_id;
    unsigned int consultations;
    unsigned int vaccines;
    unsigned int pending_consultations;
    unsigned int pending_vaccines;
    unsigned int crc32;
};

struct datasus_shutdown_request {
    unsigned int municipality_id;
    unsigned int crc32;
};

struct datasus_operation_response {
    unsigned int operation_id;
    unsigned int status;
    unsigned int result_code;
    unsigned int crc32;
};

struct datasus_register_response {
    int accepted;
    unsigned int crc32;
};

struct datasus_allocation_response {
    unsigned hyper cycle_id;
    unsigned int municipality_id;
    int accepted;
    unsigned int crc32;
};

program DATASUS_STATE_PROGRAM {
    version DATASUS_STATE_VERSION {
        datasus_operation_response REGISTER_SERVICE(datasus_register_request) = 1;
        datasus_operation_response QUERY_TRANSACTION(datasus_status_request) = 2;
    } = 1;
} = 0x31234000;

program DATASUS_MUNICIPALITY_PROGRAM {
    version DATASUS_MUNICIPALITY_VERSION {
        datasus_allocation_response SET_ALLOCATION(datasus_allocation_request) = 1;
        datasus_register_response SHUTDOWN_MUNICIPALITY(datasus_shutdown_request) = 2;
    } = 1;
} = 0x31235000;
