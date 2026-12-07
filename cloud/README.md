# SmartShelf AWS stack

Deploy in the same region as the devices’ AWS IoT Core endpoint. The existing SmartShelf AWS IoT prototype uses Stockholm (`eu-north-1`). Run these commands from `cloud/` with the AWS CLI and AWS SAM CLI configured for the target account.

```sh
aws iot describe-endpoint --endpoint-type iot:Data-ATS --region eu-north-1 --query endpointAddress --output text
sam validate --lint --region eu-north-1
sam build
sam deploy --guided --region eu-north-1
```

Enter the hostname from the first command as the `IoTDataEndpoint` stack parameter. In AWS IoT Core create things named `row-1`, `row-2`, and `row-3` as needed. For each board, create and activate its own certificate, attach it to the matching thing and attach the policy from the stack’s `RowPolicyName` output. Put the board’s credentials in the local [firmware configuration](../SmartShelfRow/README.md). Confirm an email subscription to the SNS topic from the `AlertsTopicArn` output to receive notifications.

The device publishes JSON on `smartshelf/<row_id>/events`. After DynamoDB accepts the snapshot or determines it is stale, AWS replies on `smartshelf/<row_id>/ack` with the message revision as decimal text. The table stores the live row and its accepted revisions together. Repeated messages do not create another history entry. SNS delivery may repeat when AWS retries the notification handler.


Open the `DashboardUrl` stack output and sign in as `viewer` with the `DashboardPassword` you entered during deployment. Use a unique password of at least 24 characters. The dashboard and its read-only `GET /rows` API use the same credentials over HTTPS. The page refreshes automatically every 30 seconds.
